// Host test of service and timeout mode over the RS Serial Adapter (serialadapter.c): each mode reply sets its own
// state, and the mode is still asked for in service and timeout, so the end of it is seen.
// Run: test/rssa_opmode_test.sh
#include "../source/serialadapter.c"

struct aqconfig _aqconfig_;
void LOG(const logmask_t from, const int msg_level, const char *format, ...) {}
void queueGetProgramData(emulation_type source_type, struct aqualinkdata *aqdata) {}
int PANEL_SIZE() { return 8; }
int sprintFrame(char *buff, int buff_size, const unsigned char *packet_buffer, int packet_length) { return 0; }

static struct aqualinkdata aq;
static const unsigned char get_opmode[] = {0x00, 0x01, RS_SA_OPMODE, 0x05};

static void mode_reply(unsigned char mode) {
  unsigned char p[] = {0x10,0x02,0x48,0x13,RS_SA_OPMODE,0x00,mode,0x00,0x00,0x10,0x03};
  process_rssadapter_packet(p, sizeof(p), &aq);
}

// Is the mode asked for in the next two poll cycles (100 packets each)?
static bool mode_asked(void) {
  unsigned char p[] = {0x10,0x02,0x48,0x13,RS_SA_AIRTMP,0x00,0x3c,0x00,0x00,0x10,0x03}; // any other reply
  bool asked = false;
  _rssa_q_length = 0;
  for (int i = 0; i < 200; i++) {
    process_rssadapter_packet(p, sizeof(p), &aq);
    while (_rssa_q_length > 0) {
      asked |= memcmp(get_rssa_cmd(CMD_STATUS), get_opmode, 4) == 0;
      remove_rssa_cmd();
    }
  }
  return asked;
}

int main(void) {
  const struct { unsigned char reply; aqledstate state; const char *name; } modes[] = {
    {0x00, OFF, "auto"}, {0x01, ON, "service"}, {0x00, OFF, "auto after service"},
    {0x02, FLASH, "timeout"}, {0x00, OFF, "auto after timeout"}};
  int failed = 0;

  aq.service_mode_state = LED_S_UNKNOWN;
  for (int i = 0; i < 5; i++) {
    mode_reply(modes[i].reply);
    if (aq.service_mode_state != modes[i].state) { printf("FAIL %s: state is %d, want %d\n", modes[i].name, aq.service_mode_state, modes[i].state); failed++; }
    if (modes[i].state != OFF && !mode_asked()) { printf("FAIL %s: the mode isn't asked for any more\n", modes[i].name); failed++; }
  }
  if (failed) return 1;
  printf("PASS\n");
  return 0;
}
