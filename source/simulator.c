#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <pthread.h>

#include "aqualink.h"
#include "net_services.h"
#include "packetLogger.h"

#define MAX_STACK 20
#define SIM_PKT_QUEUE_SIZE 64
#define IAQT_SIM_CTRL_PKT_LEN 19
#define IAQT_SIM_CTRL_TEXT_MAX 15

struct sim_pkt_entry {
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

bool push_simulator_cmd(unsigned char cmd);

static void reset_simulator_queues_locked(void)
{
  _sim_stack_place = 0;
  memset(_sim_commands, 0, sizeof(_sim_commands));
  _sim_ctrl_cmd_len = 0;
  memset(_sim_ctrl_cmd, 0, sizeof(_sim_ctrl_cmd));
  _sim_pkt_head = 0;
  _sim_pkt_tail = 0;
  _sim_pkt_count = 0;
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
    LOG(SIM_LOG,LOG_NOTICE, "Starting OneTouch Simulator!\n");
  } else if (type == AQUAPDA ) {
    LOG(SIM_LOG,LOG_NOTICE, "Starting PDA Simulator!\n");
  } else if (type == IAQTOUCH) {
    LOG(SIM_LOG,LOG_NOTICE, "Starting iAqualinkTouch Simulator!\n");
  } else {
    LOG(SIM_LOG,LOG_ERR, "Request to start simulator of unknown type : %d", type);
    return false;
  }

  // start the simulator
  pthread_mutex_lock(&_sim_mutex);
  reset_simulator_queues_locked();
  aqdata->simulator_packet_updated = false;
  pthread_mutex_unlock(&_sim_mutex);

  aqdata->simulator_active = type;
  aqdata->simulator_id = NUL;

  return true;
}

bool stop_simulator(struct aqualinkdata *aqdata) {
  aqdata->simulator_active = SIM_NONE;
  aqdata->simulator_id = NUL;

  pthread_mutex_lock(&_sim_mutex);
  reset_simulator_queues_locked();
  aqdata->simulator_packet_updated = false;
  pthread_mutex_unlock(&_sim_mutex);

  LOG(SIM_LOG,LOG_DEBUG, "Stoped Simulator Mode\n");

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