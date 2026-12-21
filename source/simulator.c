#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <pthread.h>

#include "aqualink.h"
#include "simulator.h"
#include "net_services.h"
#include "packetLogger.h"

#define MAX_STACK 20
#define SIM_PKT_QUEUE_SIZE 64
#define SIM_CACHE_SIZE 512
#define SIM_CACHE_GLOBAL_PAGE 0xFF
#define SIM_IAQ_LIST_CLEAR 0x41
#define IAQT_SIM_CTRL_PKT_LEN 19
#define IAQT_SIM_CTRL_TEXT_MAX 15

struct sim_pkt_entry {
  unsigned char data[AQ_MAXPKTLEN + 1];
  int length;
};

struct sim_cache_entry {
  unsigned char page_id;
  unsigned char cmd;
  unsigned char key1;
  unsigned char key2;
  unsigned char data[AQ_MAXPKTLEN + 1];
  int length;
};

static pthread_mutex_t _sim_mutex = PTHREAD_MUTEX_INITIALIZER;
int _sim_stack_place = 0;
unsigned char _sim_commands[MAX_STACK];

static unsigned char _sim_ctrl_cmd[AQ_MAXPKTLEN_SEND];
static int _sim_ctrl_cmd_len = 0;

static struct sim_pkt_entry _sim_pkt_queue[SIM_PKT_QUEUE_SIZE];
static int _sim_pkt_head = 0;
static int _sim_pkt_tail = 0;
static int _sim_pkt_count = 0;

static struct sim_cache_entry _sim_cache[SIM_CACHE_SIZE];
static int _sim_cache_count = 0;
static unsigned char _sim_cur_page = 0;
static bool _sim_has_shift = false;

bool push_simulator_cmd(unsigned char cmd);

static void reset_simulator_cache_locked(void)
{
  _sim_cache_count = 0;
  _sim_cur_page = 0;
  _sim_has_shift = false;
}

static void reset_simulator_queues_locked(void)
{
  _sim_stack_place = 0;
  memset(_sim_commands, 0, sizeof(_sim_commands));
  _sim_ctrl_cmd_len = 0;
  memset(_sim_ctrl_cmd, 0, sizeof(_sim_ctrl_cmd));
  _sim_pkt_head = 0;
  _sim_pkt_tail = 0;
  _sim_pkt_count = 0;
  reset_simulator_cache_locked();
}

static void sim_cache_append_locked(unsigned char page_id, unsigned char cmd,
                                    unsigned char key1, unsigned char key2,
                                    const unsigned char *packet, int packet_length)
{
  int slot = -1;
  if (_sim_cache_count < SIM_CACHE_SIZE) {
    slot = _sim_cache_count++;
  } else {
    // Evict all entries belonging to the oldest non-current, non-Home page
    // so we never leave an IAQTOUCH page with half its cached buttons missing.
    unsigned char evict_page = SIM_CACHE_GLOBAL_PAGE;
    for (int i = 0; i < _sim_cache_count; i++) {
      if (_sim_cache[i].page_id != _sim_cur_page &&
          _sim_cache[i].page_id != 1 &&
          _sim_cache[i].page_id != SIM_CACHE_GLOBAL_PAGE) {
        evict_page = _sim_cache[i].page_id;
        break;
      }
    }
    if (evict_page != SIM_CACHE_GLOBAL_PAGE) {
      int dst = 0;
      for (int i = 0; i < _sim_cache_count; i++) {
        if (_sim_cache[i].page_id == evict_page)
          continue;
        if (dst != i)
          _sim_cache[dst] = _sim_cache[i];
        dst++;
      }
      _sim_cache_count = dst;
      if (_sim_cache_count < SIM_CACHE_SIZE)
        slot = _sim_cache_count++;
    } else if (_sim_cache_count > 0) {
      // Single-page / non-IAQTOUCH cache overflow: drop oldest entry.
      memmove(&_sim_cache[0], &_sim_cache[1],
              sizeof(struct sim_cache_entry) * (_sim_cache_count - 1));
      slot = _sim_cache_count - 1;
    }
  }
  if (slot < 0)
    return;

  _sim_cache[slot].page_id = page_id;
  _sim_cache[slot].cmd = cmd;
  _sim_cache[slot].key1 = key1;
  _sim_cache[slot].key2 = key2;
  memcpy(_sim_cache[slot].data, packet, packet_length);
  _sim_cache[slot].length = packet_length;
}

static void sim_cache_upsert_locked(unsigned char page_id, unsigned char cmd,
                                    unsigned char key1, unsigned char key2,
                                    const unsigned char *packet, int packet_length)
{
  for (int i = 0; i < _sim_cache_count; i++) {
    if (_sim_cache[i].page_id == page_id &&
        _sim_cache[i].cmd == cmd &&
        _sim_cache[i].key1 == key1 &&
        _sim_cache[i].key2 == key2) {
      memcpy(_sim_cache[i].data, packet, packet_length);
      _sim_cache[i].length = packet_length;
      return;
    }
  }
  sim_cache_append_locked(page_id, cmd, key1, key2, packet, packet_length);
}

static void cache_simulator_packet_locked(emulation_type sim_type,
                                          const unsigned char *packet, int packet_length)
{
  unsigned char cmd = packet[PKT_CMD];

  if (sim_type == ALLBUTTON) {
    if (cmd == CMD_MSG) {
      _sim_cache_count = 0;
      sim_cache_append_locked(0, cmd, 0, 0, packet, packet_length);
    } else if (cmd == CMD_MSG_LONG) {
      sim_cache_append_locked(0, cmd, 0, 0, packet, packet_length);
    }
  } else if (sim_type == ONETOUCH || sim_type == AQUAPDA) {
    if (cmd == CMD_PDA_CLEAR) {
      _sim_cache_count = 0;
      _sim_has_shift = false;
      sim_cache_append_locked(0, cmd, 0, 0, packet, packet_length);
    } else if (cmd == CMD_PDA_SHIFTLINES) {
      _sim_has_shift = true;
      sim_cache_append_locked(0, cmd, 0, 0, packet, packet_length);
    } else if (cmd == CMD_MSG_LONG && packet_length >= 5) {
      if (!_sim_has_shift) {
        sim_cache_upsert_locked(0, cmd, packet[4], 0, packet, packet_length);
      } else {
        sim_cache_append_locked(0, cmd, packet[4], 0, packet, packet_length);
      }
    } else if (cmd == CMD_PDA_HIGHLIGHT || cmd == CMD_PDA_HIGHLIGHTCHARS) {
      if (_sim_cache_count > 0 && _sim_cache[_sim_cache_count - 1].cmd == cmd) {
        memcpy(_sim_cache[_sim_cache_count - 1].data, packet, packet_length);
        _sim_cache[_sim_cache_count - 1].length = packet_length;
      } else {
        sim_cache_append_locked(0, cmd, 0, 0, packet, packet_length);
      }
    }
  } else if (sim_type == IAQTOUCH) {
    if (cmd == CMD_PROBE || cmd == CMD_IAQ_STARTUP) {
      reset_simulator_cache_locked();
    } else if (cmd == CMD_IAQ_PAGE_START && packet_length >= 5) {
      _sim_cur_page = packet[4];
      sim_cache_upsert_locked(_sim_cur_page, cmd, 0, 0, packet, packet_length);
    } else if ((cmd == CMD_IAQ_PAGE_BUTTON || cmd == CMD_IAQ_PAGE_MSG) &&
               packet_length >= 5 && _sim_cur_page != 0) {
      sim_cache_upsert_locked(_sim_cur_page, cmd, packet[4], 0, packet, packet_length);
    } else if ((cmd == CMD_IAQ_TABLE_MSG || cmd == CMD_IAQ_PAGE_CONTINUE) &&
               packet_length >= 6 && _sim_cur_page != 0) {
      sim_cache_upsert_locked(_sim_cur_page, cmd, packet[4], packet[5], packet, packet_length);
    } else if (cmd == SIM_IAQ_LIST_CLEAR && packet_length >= 5 && _sim_cur_page != 0) {
      int dst = 0;
      for (int i = 0; i < _sim_cache_count; i++) {
        if (_sim_cache[i].page_id == _sim_cur_page &&
            _sim_cache[i].key1 == packet[4] &&
            (_sim_cache[i].cmd == CMD_IAQ_TABLE_MSG || _sim_cache[i].cmd == CMD_IAQ_PAGE_CONTINUE)) {
          continue;
        }
        if (dst != i)
          _sim_cache[dst] = _sim_cache[i];
        dst++;
      }
      _sim_cache_count = dst;
    } else if (cmd == CMD_IAQ_TITLE_MESSAGE && _sim_cur_page != 0) {
      sim_cache_upsert_locked(_sim_cur_page, cmd, 0, 0, packet, packet_length);
    } else if (cmd == CMD_IAQ_PAGE_END) {
      sim_cache_upsert_locked(SIM_CACHE_GLOBAL_PAGE, cmd, 0, 0, packet, packet_length);
    }
  }
}

static bool push_simulator_cmd_locked(unsigned char cmd)
{
  if (_sim_stack_place < MAX_STACK) {
    _sim_commands[_sim_stack_place] = cmd;
    _sim_stack_place++;
    return true;
  }

  LOG(SIM_LOG, LOG_ERR, "Command queue overflow, too many unsent commands to RS control panel\n");
  return false;
}

int simulator_cmd_length()
{
  pthread_mutex_lock(&_sim_mutex);
  int len = _sim_stack_place;
  pthread_mutex_unlock(&_sim_mutex);
  return len;
}

// External command
void simulator_send_cmd(unsigned char cmd)
{
  push_simulator_cmd(cmd);
}

void simulator_send_text(const char *text)
{
  if (text == NULL)
    text = "";

  size_t text_len = strlen(text);
  if (text_len > IAQT_SIM_CTRL_TEXT_MAX)
    text_len = IAQT_SIM_CTRL_TEXT_MAX;

  pthread_mutex_lock(&_sim_mutex);
  memset(_sim_ctrl_cmd, 0xcd, sizeof(_sim_ctrl_cmd));
  _sim_ctrl_cmd[0] = DEV_MASTER;
  _sim_ctrl_cmd[1] = CMD_IAQ_PAGE_BUTTON; // 0x24
  _sim_ctrl_cmd[2] = CMD_IAQ_CTRL_READY;  // 0x31
  if (text_len > 0)
    memcpy(&_sim_ctrl_cmd[3], text, text_len);
  _sim_ctrl_cmd[3 + text_len] = NUL;
  _sim_ctrl_cmd_len = IAQT_SIM_CTRL_PKT_LEN;

  push_simulator_cmd_locked(ACK_CMD_READY_CTRL);
  pthread_mutex_unlock(&_sim_mutex);

  LOG(SIM_LOG, LOG_DEBUG, "Queued IAQTOUCH simulator text '%.*s' (%zu bytes)\n",
      (int)text_len, text, text_len);
}

int pop_simulator_ctrl_cmd(unsigned char *out_buf, int max_len)
{
  int len = 0;

  pthread_mutex_lock(&_sim_mutex);
  if (_sim_ctrl_cmd_len > 0 && _sim_ctrl_cmd_len <= max_len) {
    memcpy(out_buf, _sim_ctrl_cmd, _sim_ctrl_cmd_len);
    len = _sim_ctrl_cmd_len;
    _sim_ctrl_cmd_len = 0;
    memset(_sim_ctrl_cmd, 0, sizeof(_sim_ctrl_cmd));
  }
  pthread_mutex_unlock(&_sim_mutex);

  if (len > 0 && getLogLevel(SIM_LOG) >= LOG_DEBUG) {
    char buff[1024];
    beautifyPacket(buff, sizeof(buff), out_buf, len, false);
    LOG(SIM_LOG, LOG_DEBUG, "Sending simulator control packet: %s\n", buff);
  }

  return len;
}

bool push_simulator_cmd(unsigned char cmd)
{
  pthread_mutex_lock(&_sim_mutex);
  bool ok = push_simulator_cmd_locked(cmd);
  pthread_mutex_unlock(&_sim_mutex);
  return ok;
}

static unsigned char pop_simulator_cmd_for_type(unsigned char receive_type, unsigned char ready_cmd)
{
  unsigned char cmd = NUL;

  pthread_mutex_lock(&_sim_mutex);
  if (_sim_stack_place > 0 && receive_type == ready_cmd) {
    cmd = _sim_commands[0];
    _sim_stack_place--;
    if (_sim_stack_place > 0)
      memmove(&_sim_commands[0], &_sim_commands[1], sizeof(unsigned char) * _sim_stack_place);
  }
  pthread_mutex_unlock(&_sim_mutex);

  if (cmd != NUL)
    LOG(SIM_LOG, LOG_DEBUG, "Sending '0x%02hhx' to controller\n", cmd);
  return cmd;
}

unsigned char pop_simulator_cmd(unsigned char receive_type)
{
  return pop_simulator_cmd_for_type(receive_type, CMD_STATUS);
}

unsigned char pop_iaqtouch_simulator_cmd(unsigned char receive_type)
{
  return pop_simulator_cmd_for_type(receive_type, CMD_IAQ_POLL);
}

bool processSimulatorPacket(unsigned char *packet, int packet_length, struct aqualinkdata *aqdata)
{
  if (packet_length <= 0 || packet_length > AQ_MAXPKTLEN) {
    LOG(SIM_LOG, LOG_WARNING, "Ignoring simulator packet with invalid length %d\n", packet_length);
    return false;
  }

  // Skip idle IAQTOUCH poll packets so we don't flood the WebSocket client.
  if (aqdata->simulator_active == IAQTOUCH && packet[PKT_CMD] == CMD_IAQ_POLL) {
    return true;
  }

  // On IAQTOUCH probe/startup, drop any queued commands so the first startup
  // poll gets a clean 0x00 ACK and the panel sends the full initial Home page.
  if (aqdata->simulator_active == IAQTOUCH &&
      (packet[PKT_CMD] == CMD_PROBE || packet[PKT_CMD] == CMD_IAQ_STARTUP)) {
    pthread_mutex_lock(&_sim_mutex);
    _sim_stack_place = 0;
    memset(_sim_commands, 0, sizeof(_sim_commands));
    _sim_ctrl_cmd_len = 0;
    memset(_sim_ctrl_cmd, 0, sizeof(_sim_ctrl_cmd));
    pthread_mutex_unlock(&_sim_mutex);
  }

  if ( getLogLevel(SIM_LOG) >= LOG_DEBUG ) {
    char buff[1024];
    beautifyPacket(buff, 1024, packet, packet_length, false);
    LOG(SIM_LOG,LOG_DEBUG, "Received message : %s", buff);
  }

  pthread_mutex_lock(&_sim_mutex);
  cache_simulator_packet_locked(aqdata->simulator_active, packet, packet_length);
  if (_sim_pkt_count == SIM_PKT_QUEUE_SIZE) {
    _sim_pkt_head = (_sim_pkt_head + 1) % SIM_PKT_QUEUE_SIZE;
    _sim_pkt_count--;
    LOG(SIM_LOG, LOG_DEBUG, "Simulator packet queue full, dropping oldest packet\n");
  }
  memcpy(_sim_pkt_queue[_sim_pkt_tail].data, packet, packet_length);
  _sim_pkt_queue[_sim_pkt_tail].length = packet_length;
  _sim_pkt_tail = (_sim_pkt_tail + 1) % SIM_PKT_QUEUE_SIZE;
  _sim_pkt_count++;
  pthread_mutex_unlock(&_sim_mutex);

  broadcast_simulator_message();

  return true;
}

void replay_simulator_cache(struct aqualinkdata *aqdata, sim_replay_cb_t send_cb, void *ctx)
{
  if (aqdata == NULL || send_cb == NULL || aqdata->simulator_id == NUL)
    return;

  pthread_mutex_lock(&_sim_mutex);
  int cap = _sim_cache_count;
  pthread_mutex_unlock(&_sim_mutex);
  if (cap <= 0)
    return;

  if (cap + 16 < SIM_CACHE_SIZE)
    cap += 16;
  else
    cap = SIM_CACHE_SIZE;

  struct sim_pkt_entry *snapshot = malloc(sizeof(struct sim_pkt_entry) * cap);
  if (snapshot == NULL)
    return;

  int snap_count = 0;

  pthread_mutex_lock(&_sim_mutex);
  if (_sim_cache_count > 0) {
    if (aqdata->simulator_active == IAQTOUCH) {
      unsigned char pages[SIM_CACHE_SIZE];
      int page_count = 0;
      bool has_cur_page = false;

      for (int i = 0; i < _sim_cache_count; i++) {
        unsigned char pid = _sim_cache[i].page_id;
        if (pid == SIM_CACHE_GLOBAL_PAGE)
          continue;
        if (pid == _sim_cur_page) {
          has_cur_page = true;
          continue;
        }
        bool seen = false;
        for (int j = 0; j < page_count; j++) {
          if (pages[j] == pid) {
            seen = true;
            break;
          }
        }
        if (!seen && page_count < SIM_CACHE_SIZE)
          pages[page_count++] = pid;
      }
      if (has_cur_page && page_count < SIM_CACHE_SIZE)
        pages[page_count++] = _sim_cur_page;

      for (int p = 0; p < page_count; p++) {
        unsigned char pid = pages[p];
        // PAGE_START first for this page
        for (int i = 0; i < _sim_cache_count && snap_count < cap; i++) {
          if (_sim_cache[i].page_id == pid && _sim_cache[i].cmd == CMD_IAQ_PAGE_START) {
            memcpy(snapshot[snap_count].data, _sim_cache[i].data, _sim_cache[i].length);
            snapshot[snap_count].length = _sim_cache[i].length;
            snap_count++;
          }
        }
        // Remaining cached elements for this page
        for (int i = 0; i < _sim_cache_count && snap_count < cap; i++) {
          if (_sim_cache[i].page_id == pid && _sim_cache[i].cmd != CMD_IAQ_PAGE_START) {
            memcpy(snapshot[snap_count].data, _sim_cache[i].data, _sim_cache[i].length);
            snapshot[snap_count].length = _sim_cache[i].length;
            snap_count++;
          }
        }
      }

      // Global PAGE_END (latest panel timestamp)
      for (int i = 0; i < _sim_cache_count && snap_count < cap; i++) {
        if (_sim_cache[i].page_id == SIM_CACHE_GLOBAL_PAGE && _sim_cache[i].cmd == CMD_IAQ_PAGE_END) {
          memcpy(snapshot[snap_count].data, _sim_cache[i].data, _sim_cache[i].length);
          snapshot[snap_count].length = _sim_cache[i].length;
          snap_count++;
        }
      }
    } else {
      for (int i = 0; i < _sim_cache_count && snap_count < cap; i++) {
        memcpy(snapshot[snap_count].data, _sim_cache[i].data, _sim_cache[i].length);
        snapshot[snap_count].length = _sim_cache[i].length;
        snap_count++;
      }
    }
  }
  pthread_mutex_unlock(&_sim_mutex);

  for (int i = 0; i < snap_count; i++) {
    memcpy(aqdata->simulator_packet, snapshot[i].data, snapshot[i].length);
    aqdata->simulator_packet_length = snapshot[i].length;
    send_cb(aqdata, ctx);
  }

  free(snapshot);
}

bool pop_simulator_packet(struct aqualinkdata *aqdata)
{
  bool has_pkt = false;

  pthread_mutex_lock(&_sim_mutex);
  if (_sim_pkt_count > 0) {
    memcpy(aqdata->simulator_packet, _sim_pkt_queue[_sim_pkt_head].data, _sim_pkt_queue[_sim_pkt_head].length);
    aqdata->simulator_packet_length = _sim_pkt_queue[_sim_pkt_head].length;
    _sim_pkt_head = (_sim_pkt_head + 1) % SIM_PKT_QUEUE_SIZE;
    _sim_pkt_count--;
    has_pkt = true;
  }
  aqdata->simulator_packet_updated = (_sim_pkt_count > 0);
  pthread_mutex_unlock(&_sim_mutex);

  return has_pkt;
}

bool start_simulator(struct aqualinkdata *aqdata, emulation_type type) {

  // If we are a PDA panel and PDA sim, we are connected, so just set that
  // since PDA only panel can only handle one remote ID.
  if (isPDA_PANEL && type == AQUAPDA) {
    aqdata->simulator_active = type;
    aqdata->simulator_id = _aqconfig_.device_id;
  }

  // if type is same AND id is valid, sim is already started, their is nothing to do.
  if (aqdata->simulator_active == type) {
    if (aqdata->simulator_id >= 0x40 && aqdata->simulator_id <= 0x43) {
      LOG(SIM_LOG,LOG_NOTICE, "OneTouch Simulator already active!\n");
      return true;
    } else if (aqdata->simulator_id >= 0x08 && aqdata->simulator_id <= 0x0a) {
      LOG(SIM_LOG,LOG_NOTICE, "AllButton Simulator already active!\n");
      return true;
    } else if (aqdata->simulator_id >= 0x30 && aqdata->simulator_id <= 0x33) {
      LOG(SIM_LOG,LOG_NOTICE, "iAqualinkTouch Simulator already active!\n");
      return true;
    } else if (aqdata->simulator_id >= 0x60 && aqdata->simulator_id <= 0x63) {
      LOG(SIM_LOG,LOG_NOTICE, "PDA Simulator already active!\n");
      return true;
    }
  }

  // Check it's a valid request
  if (type == ALLBUTTON) {
    LOG(SIM_LOG,LOG_NOTICE, "Starting AllButton Simulator!\n");
  } else if (type == ONETOUCH) {
    if (doesPanelSupport(aqdata, RSP_SUP_ONET) == RSP_NOT_SUPPORTED) {
      LOG(SIM_LOG,LOG_ERR, "Request to start OneTouch simulator on non-OneTouch panel\n");
      return false;
    }
    LOG(SIM_LOG,LOG_NOTICE, "Starting OneTouch Simulator!\n");
  } else if (type == AQUAPDA ) {
    if (!isPDA_PANEL && doesPanelSupport(aqdata, RSP_SUP_PALM) == RSP_NOT_SUPPORTED) {
      LOG(SIM_LOG,LOG_ERR, "Request to start OneTouch simulator on non-OneTouch panel\n");
      return false;
    }
    LOG(SIM_LOG,LOG_NOTICE, "Starting PDA Simulator!\n");
  } else if (type == IAQTOUCH) {
    if (doesPanelSupport(aqdata, RSP_SUP_AQLT) == RSP_NOT_SUPPORTED) {
      LOG(SIM_LOG,LOG_ERR, "Request to start iAqualinkTouch simulator on non-iAqualinkTouch panel\n");
      return false;
    }
    LOG(SIM_LOG,LOG_NOTICE, "Starting iAqualinkTouch Simulator!\n");
  } else {
    LOG(SIM_LOG,LOG_ERR, "Request to start simulator of unknown type : %d", type);
    return false;
  }

  // Clear simulator_id before resetting queues or assigning the new type so
  // the serial thread cannot match an old ID against the new simulator type.
  aqdata->simulator_active = SIM_NONE;
  aqdata->simulator_id = NUL;

  pthread_mutex_lock(&_sim_mutex);
  reset_simulator_queues_locked();
  aqdata->simulator_packet_updated = false;
  pthread_mutex_unlock(&_sim_mutex);

  aqdata->simulator_active = type;

  return true;
}

bool stop_simulator(struct aqualinkdata *aqdata) {
  aqdata->simulator_active = SIM_NONE;
  aqdata->simulator_id = NUL;

  pthread_mutex_lock(&_sim_mutex);
  reset_simulator_queues_locked();
  aqdata->simulator_packet_updated = false;
  pthread_mutex_unlock(&_sim_mutex);

  LOG(SIM_LOG,LOG_NOTICE, "Stopped Simulator Mode\n");

  return true;
}

bool is_simulator_packet(struct aqualinkdata *aqdata, unsigned char *packet, int packet_length) {

    if ( (aqdata->simulator_active == ONETOUCH && packet[PKT_DEST] >= 0x40 && packet[PKT_DEST] <= 0x43) ||
         (aqdata->simulator_active == ALLBUTTON && packet[PKT_DEST] >= 0x08 && packet[PKT_DEST] <= 0x0a) ||
         (aqdata->simulator_active == IAQTOUCH && packet[PKT_DEST] >= 0x30 && packet[PKT_DEST] <= 0x33) ||
         (aqdata->simulator_active == AQUAPDA && packet[PKT_DEST] >= 0x60 && packet[PKT_DEST] <= 0x63) ) {
      return true;
    } else {
      return false;
    }
}