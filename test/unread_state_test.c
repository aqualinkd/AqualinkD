// Host test of start-up: what the panel hasn't sent yet is unknown, so it isn't published, and a request for it
// doesn't press its AllButton key (the keys toggle).
// Run: test/unread_state_test.sh
#include "../source/net_services.c"
#include "aq_panel.h"
#include "allbutton.h"

struct aqconfig _aqconfig_;
int mg_log_level;

static struct aqualinkdata aq;
static struct mg_connection conn;
static char sent[8192];           // what was published, in order: "Filter_Pump=1 Spa=0 "
static unsigned char pressed;     // last AllButton key
static int freeze_off_events = 0, timers = 0;

// Mongoose and the rest of AqualinkD, as far as this path calls them.
struct mg_str mg_str_s(const char *s) { struct mg_str r = {(char *)s, s ? strlen(s) : 0}; return r; }
uint16_t mg_mqtt_pub(struct mg_connection *c, const struct mg_mqtt_opts *o) {
  const char *name = strchr(o->topic.buf, '/') + 1;
  if (strchr(name, '/') == NULL && strcmp(name, DISPLAY_MSG_TOPIC) != 0)
    snprintf(sent + strlen(sent), sizeof(sent) - strlen(sent), "%s=%.*s ", name, (int)o->message.len, o->message.buf);
  return 0;
}
void LOG(const logmask_t from, const int msg_level, const char *format, ...) {}
int getLogLevel(logmask_t from) { return LOG_ERR; }
const char *getAqualinkDStatusMessage(struct aqualinkdata *aqdata) { return ""; }
char *cleanalloc(char *str) { return strdup(str); }
void set_aqualink_rssadapter_aux_state(const aqkey *button, bool turnOn) {}
void aq_send_allb_cmd(unsigned char cmd) { pressed = cmd; }
bool in_programming_mode(struct aqualinkdata *aqdata) { return false; }
bool in_light_programming_mode(struct aqualinkdata *aqdata) { return false; }
void kick_aq_program_thread(struct aqualinkdata *aqdata, emulation_type source_type) {}
void aq_programmer(program_type type, aqkey *button, int value, int value2, struct aqualinkdata *aqdata) {}
void clear_timer(struct aqualinkdata *aqdata, int deviceIndex) {}
void start_timer(struct aqualinkdata *aqdata, int deviceIndex, int min, uint32_t sec) { timers++; }
bool event_happened_set_device_state(reset_event_type type, struct aqualinkdata *aqdata) { if (type == AQS_FRZ_PROTECT_OFF) freeze_off_events++; return true; }
char *stripwhitespace(char *str) { return str; }
char *stristr(const char *haystack, const char *needle) { return strcasestr(haystack, needle); }
int rsm_strncpy(char *dest, const unsigned char *src, int dest_len, int src_len) { snprintf(dest, dest_len, "%.*s", src_len, src); return strlen(dest); }

static void fail(const char *what, const char *want) { printf("FAIL %s:\n  got  %s\n  want %s\n", what, sent, want); exit(1); }
static void broadcast(void) { sent[0] = '\0'; mqtt_broadcast_aqualinkstate(&conn); aq.is_dirty = false; }
static void expect_sent(const char *want, const char *what) { broadcast(); if (strcmp(sent, want) != 0) fail(what, want); }

static void panel_status(unsigned char led_byte2) { // filter pump is in the second byte
  unsigned char p[] = {0x10,0x02,0x08,CMD_STATUS,0x00,led_byte2,0x00,0x00,0x00,0x2a + led_byte2,0x10,0x03};
  process_allbutton_packet(p, sizeof(p), &aq);
}
static void loop_start(void) {
  unsigned char p[] = {0x10,0x02,0x08,CMD_MSG_LOOP_ST,0x00,0x00,0x10,0x03};
  process_allbutton_packet(p, sizeof(p), &aq);
}
static void message(const char *text) { // up to 16 characters in one packet (0), longer in five (1 to 5)
  bool is_long = strlen(text) > AQ_MSGLEN;
  char padded[AQ_MSGLONGLEN + 1];
  snprintf(padded, sizeof(padded), "%-80s", text);
  for (int part = is_long ? 1 : 0; part <= (is_long ? 5 : 0); part++) {
    unsigned char p[24] = {0x10,0x02,0x08,is_long ? CMD_MSG_LONG : CMD_MSG,part};
    memcpy(p + 5, padded + (part > 1 ? part - 1 : 0) * AQ_MSGLEN, AQ_MSGLEN);
    process_allbutton_packet(p, sizeof(p), &aq);
  }
}

static void setup(int size, bool combo, bool dual) { // as main_loop() starts
  memset(&aq, 0, sizeof(aq));
  memset(&_aqconfig_, 0, sizeof(_aqconfig_));
  _aqconfig_.mqtt_aq_topic = "aqualinkd";
  _aqconfig_.device_pre_state = true;
  aq.air_temp = aq.pool_temp = aq.spa_temp = aq.pool_htr_set_point = aq.spa_htr_set_point = TEMP_UNKNOWN;
  aq.chiller_set_point = aq.frz_protect_set_point = aq.swg_percent = aq.swg_ppm = aq.ph = aq.orp = TEMP_UNKNOWN;
  aq.swg_led_state = aq.service_mode_state = aq.frz_protect_state = LED_S_UNKNOWN;
  aq.ar_swg_device_status = SWG_STATUS_UNKNOWN;
  aq.battery = OK;
  _aqualink_data = &aq;
  setPanel(&aq, true, size, combo, dual);
  reset_last_mqtt_status();
  pressed = NUL;
}
static void request(action_type type, int index, int value, unsigned char want_key, bool want_taken, const char *what) {
  pressed = NUL;
  bool taken = panel_device_request(&aq, type, index, value, NET_MQTT);
  if (taken != want_taken) { printf("FAIL %s, %s: request %s\n", what, aq.aqbuttons[index].name, taken ? "taken" : "refused"); exit(1); }
  if (pressed != want_key) { printf("FAIL %s, %s: pressed 0x%02x, want 0x%02x\n", what, aq.aqbuttons[index].name, pressed, want_key); exit(1); }
}

int main(void) {
  static const struct { int size; bool combo, dual; } panels[] = {
    {4,1,0},{6,1,0},{8,1,0},{12,1,0},{16,1,0},{24,1,0},{32,1,0},{4,0,0},{6,0,0},{8,0,0},{12,0,0},{16,0,0},{24,0,0},{32,0,0},
    {6,1,1},{10,1,1},{14,1,1},{22,1,1},{30,1,1}};
  char what[40];
  int circuits = 0;

  // Every panel: nothing published and no key pressed before the first status, whatever is asked for.
  for (int n = 0; n < (int)(sizeof(panels) / sizeof(panels[0])); n++) {
    snprintf(what, sizeof(what), "panel size %d%s%s", panels[n].size, panels[n].combo ? "" : " Only", panels[n].dual ? " dual" : "");
    setup(panels[n].size, panels[n].combo, panels[n].dual);
    expect_sent("Battery=1 ", what);
    for (int i = 0; i < aq.total_buttons; i++) {
      static const action_type types[] = {ON_OFF, TIMER, TIMER_SEC, LIGHT_MODE, LIGHT_BRIGHTNESS, LIGHT_RGB};
      for (int t = 0; t < 6; t++) request(types[t], i, 1, NUL, false, what);
      request(ON_OFF, i, 0, NUL, false, what);
      circuits++;
    }
    if (timers != 0) { printf("FAIL %s: started a timer for a circuit it didn't switch\n", what); exit(1); }
    panel_status(0x10); // pump on, everything else off
    broadcast();
    for (int i = 0; i < aq.total_buttons; i++) {
      char want[40];
      if ((aq.aqbuttons[i].led - aq.aqualinkleds) >= 20) continue;
      snprintf(want, sizeof(want), "%s=%d ", aq.aqbuttons[i].name, i == PUMP_INDEX);
      if (strstr(sent, want) == NULL) fail(what, want);
    }
    request(ON_OFF, PUMP_INDEX, 1, NUL, true, what);                             // already on
    request(ON_OFF, PUMP_INDEX, 0, aq.aqbuttons[PUMP_INDEX].code, true, what);
    panel_status(0x00);                                                    // so the next panel's first status isn't a duplicate
  }

  // B5-B8 aren't in the LED status, and without the RS Serial Adapter they're never read, so they only wait for the first one.
  setup(16, true, false);
  panel_status(0x10);
  request(ON_OFF, 13, 1, aq.aqbuttons[13].code, true, "B5 after the first status");

  // The web and MQTT reply to a refused request.
  setup(16, true, false);
  static const char *uris[] = {"Filter_Pump/set", "Filter_Pump/timer/set", "Filter_Pump/program/set", "Filter_Pump/brightness/set", "Filter_Pump/rgb/set"};
  for (int i = 0; i < 5; i++) {
    char *reply = NULL;
    if (action_URI(NET_API, uris[i], strlen(uris[i]), 1, false, &reply) != uBad || reply == NULL || strcmp(reply, NOT_READY) != 0) {
      printf("FAIL reply to a refused %s: %s\n", uris[i], reply ? reply : "none"); exit(1);
    }
  }
  // Freeze protect can't be switched, the current state is sent back, if there is one.
  struct mg_mqtt_message msg = {.topic = mg_str_s("aqualinkd/Freeze_Protect/set"), .data = mg_str_s("1")};
  sent[0] = '\0'; action_mqtt_message(&conn, &msg);
  if (strstr(sent, "Freeze_Protect=")) fail("Freeze_Protect/set, state not read", "no Freeze_Protect");
  aq.frz_protect_state = OFF;
  sent[0] = '\0'; action_mqtt_message(&conn, &msg);
  if (strstr(sent, "Freeze_Protect=0 ") == NULL) fail("Freeze_Protect/set, state read", "Freeze_Protect=0");

  // Another keypad's page can report one button before the first LED status, that says nothing about the rest.
  aq.aqbuttons[PUMP_INDEX].led->state = ON;
  request(ON_OFF, SPA_INDEX, 1, NUL, false, "only the pump read");

  // Virtual buttons have no key and some are never reported, so they don't wait.
  setup(16, true, false);
  addVirtualButton(&aq, "Test", 1);
  request(ON_OFF, aq.total_buttons - 1, 1, NUL, true, "virtual button");

  // PDA has its own programmer, which reads the state first.
  setup(16, true, false);
  _aqconfig_.paneltype_mask |= RSP_PDA;
  request(ON_OFF, PUMP_INDEX, 1, NUL, true, "PDA");

  // Service mode and freeze protect: nothing until a whole loop of messages has gone by. We join part way through one.
  setup(16, true, false);
  broadcast();
  message("AIR TEMP 60`F"); loop_start();
  broadcast();
  if (strstr(sent, "Service_Mode") || strstr(sent, "Freeze_Protect")) fail("part of a loop", "no Service_Mode or Freeze_Protect");
  message("AIR TEMP 60`F"); loop_start();
  expect_sent("Service_Mode=0 Freeze_Protect=0 ", "first whole loop");
  if (freeze_off_events != 0) { printf("FAIL start-up counted as freeze protect turning off\n"); exit(1); }

  aq.service_mode_state = LED_S_UNKNOWN; // on its own it has to be published as well
  message("AIR TEMP 60`F"); aq.is_dirty = false; loop_start();
  if (!aq.is_dirty) { printf("FAIL service mode read, but not marked to publish\n"); exit(1); }

  // If they're on, that's published as soon as the message is seen, and off once a whole loop goes by without it.
  setup(16, true, false);
  broadcast();
  message(LNG_MSG_FREEZE_PROTECTION_ACTIVATED); message(LNG_MSG_SERVICE_ACTIVE); // any later message clears service mode
  expect_sent("Service_Mode=1 Freeze_Protect=1 ", "service mode and freeze protect on");
  loop_start(); message("AIR TEMP 60`F"); loop_start();
  expect_sent("Service_Mode=0 Freeze_Protect=0 ", "service mode and freeze protect off again");

  // The freeze setpoint can be read before the state, or after it (the state is sent again).
  setup(16, true, false);
  aq.frz_protect_set_point = 38;
  broadcast();
  if (strstr(sent, "Freeze_Protect=")) fail("freeze setpoint, state not read", "no Freeze_Protect");
  aq.frz_protect_state = ON;
  expect_sent("Freeze_Protect=1 ", "freeze protect on");
  aq.frz_protect_set_point = 36;
  broadcast();
  if (strstr(sent, "Freeze_Protect=1 ") == NULL) fail("freeze setpoint, state read", "Freeze_Protect=1");

  printf("PASS (%d circuits)\n", circuits);
  return 0;
}
