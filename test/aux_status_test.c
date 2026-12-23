// Host test of where aux status lands: RS Serial Adapter replies (serialadapter.c) and Remote Power Center status
// frames (devices_jandy.c) must set the button with that circuit's serial adapter ID (B5=AUX12 ... D8=AUX31) and no
// other, on the real button tables from setPanel().
// Run: test/aux_status_test.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CONFIG_C // this file holds _aqconfig_
#include "aqualink.h"
#include "config.h"
#include "aq_panel.h"
#include "serialadapter.h"

bool processPacketToRemotePowerCenter(unsigned char *packet_buffer, int packet_length, struct aqualinkdata *aqdata);

// Called on the way, not part of the test.
void LOG(const logmask_t from, const int msg_level, const char *format, ...) {}
int getLogLevel(logmask_t from) { return LOG_ERR; }
void queueGetProgramData(emulation_type source_type, struct aqualinkdata *aqdata) {}

static struct aqualinkdata aq;
static int checks = 0;

static void all_off(void) {
  for (int i = 0; i < aq.total_buttons; i++) aq.aqbuttons[i].led->state = OFF;
  aq.is_dirty = false;
}

// Only the button called want is on; NULL = no button is.
static void expect_on(const char *want, const char *what) {
  bool found = false;
  for (int i = 0; i < aq.total_buttons; i++) {
    bool on = aq.aqbuttons[i].led->state == ON, is_want = want && strcmp(aq.aqbuttons[i].name, want) == 0;
    if (on != is_want) { printf("FAIL %s: %s is %s, want %s on\n", what, aq.aqbuttons[i].name, on ? "ON" : "OFF", want ? want : "nothing"); exit(1); }
    found |= is_want;
  }
  if (want && !found) { printf("FAIL %s: panel has no %s\n", what, want); exit(1); }
  if (aq.is_dirty != (want != NULL)) { printf("FAIL %s: is_dirty is %d\n", what, aq.is_dirty); exit(1); }
  checks++;
}

static void adapter_reply(int aux, unsigned char state) {
  unsigned char p[] = {0x10,0x02,0x48,0x13,0x03,0x00,state,RS_SA_AUX12 + aux - 12,0x00,0x10,0x03};
  process_rssadapter_packet(p, sizeof(p), &aq);
}

static void rpc_frame(char bank, int relay) { // status with one relay on, 0 = all off
  unsigned char p[] = {0x10,0x02,0x28 + bank - 'B',0x02,0x01,0x00,0x00,0x00,0x00,0x00,0x10,0x03};
  if (relay) p[4 + (relay + 2) / 4] |= 1 << (((relay + 2) % 4) * 2); // relay n is LED n+3
  processPacketToRemotePowerCenter(p, sizeof(p), &aq);
}

// Every circuit of the fitted banks, by both routes. Banks above last_bank aren't in panel_type.
static void check_panel(int size, bool combo, const char *fitted, char last_bank) {
  setPanel(&aq, true, size, combo, false);
  for (const char *b = fitted; *b; b++) rpc_frame(*b, 0); // seen on the bus before anything is on
  for (const char *b = fitted; *b; b++) {
    for (int relay = (*b == 'B' ? 5 : 1); relay <= 8; relay++) { // B1-B4 come from AllButton
      char name[8], what[64];
      snprintf(name, sizeof(name), "Aux_%c%d", *b, relay);
      const char *want = *b <= last_bank ? name : NULL;

      snprintf(what, sizeof(what), "RS-%d %s, banks %s, %c%d frame", size, combo ? "Combo" : "Only", fitted, *b, relay);
      all_off(); rpc_frame(*b, relay); expect_on(want, what);

      if (!want) continue; // not polled
      snprintf(what, sizeof(what), "RS-%d %s, %c%d adapter reply", size, combo ? "Combo" : "Only", *b, relay);
      all_off(); adapter_reply(8 * (*b - 'B') + 7 + relay, 0x01); expect_on(want, what);
      aq.is_dirty = false; adapter_reply(8 * (*b - 'B') + 7 + relay, 0x00);
      aq.is_dirty = false; expect_on(NULL, what);
    }
  }
}

// Dual panels have no AUX7 and which IDs they use isn't known, so only check the last ID stays off the heaters.
static void check_dual(int size, int last_aux) {
  setPanel(&aq, true, size, true, true);
  all_off(); adapter_reply(last_aux, 0x01);
  for (int i = 0; i < aq.total_buttons; i++) {
    if ((aq.aqbuttons[i].code == KEY_POOL_HTR || aq.aqbuttons[i].code == KEY_SPA_HTR) && aq.aqbuttons[i].led->state != OFF) {
      printf("FAIL RS-2/%d: AUX%d reply set %s\n", size, last_aux, aq.aqbuttons[i].name); exit(1);
    }
  }
  checks++;
}

int main(void) {
  for (int combo = 1; combo >= 0; combo--) {
    check_panel(16, combo, "B", 'B');
    check_panel(24, combo, "BC", 'C');
    check_panel(32, combo, "BCD", 'D');
    check_panel(32, combo, "BD", 'D'); // no C: D stays D
    check_panel(24, combo, "BD", 'C'); // bank that panel_type doesn't have: skipped, not a heater
    check_panel(16, combo, "BD", 'B');
    check_panel(12, combo, "B", 'A');  // B1-B4 only
  }

  check_dual(14, 15);
  check_dual(22, 23);
  check_dual(30, 31);

  // Buttons set up again with a smaller panel: Extra_Aux must not keep the ID of the aux that was there.
  setPanel(&aq, true, 32, true, false);
  setPanel(&aq, true, 24, true, false);
  for (int relay = 1; relay <= 8; relay++) { all_off(); rpc_frame('D', relay); expect_on(NULL, "RS-32 to RS-24, D frame"); }

  printf("PASS (%d checks)\n", checks);
  return 0;
}
