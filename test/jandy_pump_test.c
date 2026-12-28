// Host test of a Jandy pump's state from its own RS485 replies (devices_jandy.c), and from it not replying.
// Run: test/jandy_pump_test.sh
#include <stdio.h>
#include <stdlib.h>
#define CONFIG_C // this file holds _aqconfig_
#include "aqualink.h"
#include "config.h"
#include "aq_serial.h"
#include "devices_jandy.h"
#include "allbutton.h"

// Called on the way, not part of the test.
void LOG(const logmask_t from, const int msg_level, const char *format, ...) {}
int getLogLevel(logmask_t from) { return LOG_ERR; }

static struct aqualinkdata aq;
#define pump_led aq.aqualinkleds[6] // The Filter Pump's
static aqkey button = {.led = &pump_led};

static void ask(unsigned char cmd) { unsigned char p[] = {0x10,0x02,0x78,cmd,0x00,0x60,0x27,0x00,0x10,0x03}; processJandyPacket(p, sizeof(p), &aq); }
static void reply(unsigned char cmd, unsigned char b6, unsigned char b7, unsigned char b8) {
  unsigned char p[] = {0x10,0x02,0x00,CMD_EPUMP_STATUS,cmd,0x00,b6,b7,b8,0x00,0x10,0x03};
  processJandyPacket(p, sizeof(p), &aq);
}
static void no_reply(void) { unsigned char p[] = {0x10,0x02,0x08,CMD_PROBE,0x00,0x10,0x03}; processJandyPacket(p, sizeof(p), &aq); }

static void leds(aqledstate pump) { unsigned char p[] = {0x10,0x02,0x08,CMD_STATUS,0x00,pump == ON ? 0x10 : 0x00,0x00,0x00,0x00,0x00,0x10,0x03}; processLEDstate(&aq, p, ALLB_LOG); }

static void expect(const char *what, int rpm, int watts, panel_vsp_status status) {
  pump_detail *p = &aq.pumps[0];
  if (p->rpm != rpm || p->watts != watts || p->pStatus != status) {
    printf("FAIL %s: %d rpm %d watts status %d, want %d %d %d\n", what, p->rpm, p->watts, p->pStatus, rpm, watts, status);
    exit(1);
  }
}
static void running(void) {
  ask(CMD_EPUMP_RPM); reply(CMD_EPUMP_RPM, 0x60, 0x27, 0x00);       // 2520 rpm
  ask(CMD_EPUMP_WATTS); reply(CMD_EPUMP_WATTS, 0x05, 0x1d, 0x05); // 1309 watts
}

int main(void) {
  _aqconfig_.read_RS485_devmask = READ_RS485_JAN_PUMP;
  aq.num_pumps = 1;
  aq.pumps[0] = (pump_detail){.pumpID = 0x78, .prclType = JANDY, .button = &button, .pStatus = PS_OFF};

  _aqconfig_.paneltype_mask = RSP_IAQT;
  pump_led.state = ON;
  aq.pumps[0].pStatus = PS_OK;
  running();
  expect("running", 2520, 1309, PS_OK);
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("no reply while it should be on", 0, 0, PS_OFFLINE);
  running();
  expect("replying again", 2520, 1309, PS_OK);

  aq.pumps[0].pStatus = PS_PRIMING;
  running();
  expect("the panel says priming", 2520, 1309, PS_PRIMING);
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("no reply while priming", 0, 0, PS_OFFLINE);
  aq.pumps[0].pStatus = PS_ERROR;
  running();
  expect("the panel says error", 2520, 1309, PS_ERROR);
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("no reply in error", 0, 0, PS_ERROR);

  pump_led.state = OFF;
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("no reply while off", 0, 0, PS_OFF);
  running();
  expect("a last reply while off", 2520, 1309, PS_OFF);

  pump_led.state = ON;
  ask(CMD_EPUMP_RPM); no_reply();
  expect("no reply yet, just turned on", 0, 0, PS_OFF);

  pump_led.state = LED_S_UNKNOWN;
  aq.pumps[0].pStatus = PS_OK;
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("no reply before the panel has said if it's on", 0, 0, PS_OFF);

  pump_led.state = ON;
  aq.pumps[0].pStatus = PS_OK;
  running();
  aq.pumps[0].pumpID = 0x79;
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("no reply from another pump", 2520, 1309, PS_OK);

  // With only the AllButton ID the replies are all there is; any of the others has a page that says more.
  static const uint32_t pages[] = {0, RSP_ONET, RSP_IAQT, RSP_PDA};
  aq.pumps[0].pumpID = 0x78;
  for (int i = 0; i < 4; i++) {
    _aqconfig_.paneltype_mask = pages[i];
    aq.pumps[0].pStatus = PS_OFF;
    running();
    expect(i ? "turned on, the panel's page hasn't said" : "turned on, only AllButton", 2520, 1309, i ? PS_OFF : PS_OK);
  }
  _aqconfig_.paneltype_mask = 0;
  aq.pumps[0].pStatus = PS_OFF;
  ask(CMD_EPUMP_RPM); reply(CMD_EPUMP_RPM, 0x00, 0x00, 0x00);
  expect("0 rpm, only AllButton", 0, 1309, PS_OFF);
  running();
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("no reply, only AllButton", 0, 0, PS_OFFLINE);
  running();
  pump_led.state = OFF;
  ask(CMD_EPUMP_WATTS); no_reply();
  expect("turned off, only AllButton", 0, 0, PS_OFF);

  // Off in the first status after AqualinkD starts.
  pump_led.state = LED_S_UNKNOWN;
  aq.pumps[0].rpm = aq.pumps[0].watts = TEMP_UNKNOWN;
  leds(OFF);
  expect("off at the start", 0, 0, PS_OFF);

  // The panel turns the light off while the pump still answers.
  for (int i = 0; i < 4; i++) {
    _aqconfig_.paneltype_mask = pages[i];
    leds(ON);
    aq.pumps[0].pStatus = PS_OK;
    running();
    leds(ON);
    expect("still on", 2520, 1309, PS_OK);
    leds(OFF);
    expect("turned off, still answering", 0, 0, PS_OFF);
    leds(ON);
    aq.pumps[0].pStatus = PS_OK;
    running();
    pump_led.state = OFF; // Pre-set by AqualinkD's own request
    running();
    leds(OFF);
    expect("turned off by AqualinkD", 0, 0, PS_OFF);
  }
  aq.pumps[0].pStatus = PS_OK;
  running();
  leds(OFF);
  expect("running with its light off all along", 2520, 1309, PS_OK);
  aqled other = {ON};
  button.led = &other;
  leds(ON); leds(OFF);
  expect("another button turned off", 2520, 1309, PS_OK);
  button.led = &pump_led;
  aq.pumps[0].prclType = PENTAIR;
  leds(ON); leds(OFF);
  expect("not a Jandy pump", 2520, 1309, PS_OK);
  aq.pumps[0].prclType = JANDY;
  _aqconfig_.read_RS485_devmask = 0;
  leds(ON); leds(OFF);
  expect("not reading pumps", 2520, 1309, PS_OK);

  printf("ok: Jandy pump state follows its replies\n");
  return 0;
}
