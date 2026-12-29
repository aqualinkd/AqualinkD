// Host test of a pump's state from the OneTouch "Equipment Status" page (onetouch.c).
// Run: test/onetouch_pump_test.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CONFIG_C // this file holds _aqconfig_
#include "aqualink.h"
#include "config.h"
#include "aq_serial.h"
#include "onetouch.h"

// Called on the way, not part of the test.
void LOG(const logmask_t from, const int msg_level, const char *format, ...) {}
int getLogLevel(logmask_t from) { return LOG_ERR; }
void kick_aq_program_thread(struct aqualinkdata *aqdata, emulation_type source_type) {}
void queueGetProgramData(emulation_type source_type, struct aqualinkdata *aqdata) {}
bool in_ot_programming_mode(struct aqualinkdata *aqdata) { return false; }
bool ot_queue_cmd(unsigned char cmd) { return true; }
int PANEL_SIZE() { return 16; }

static struct aqualinkdata aq;
static aqkey button = {.name = "Filter_Pump"};

static void line(int n, const char *text) {
  unsigned char p[AQ_MAXPKTLEN] = {0x10,0x02,0x41,CMD_MSG_LONG,n};
  strncpy((char *)p + 5, text, AQ_MSGLEN);
  process_onetouch_packet(p, 5 + AQ_MSGLEN + 3, &aq);
}
static void command(unsigned char cmd) { unsigned char p[AQ_MAXPKTLEN] = {0x10,0x02,0x41,cmd,0xff}; process_onetouch_packet(p, 9, &aq); }

// A page as the panel sends it: clear, its lines, then a status packet once it's complete.
static void page(const char *title, const char *l2, const char *l3, const char *l4) {
  command(CMD_PDA_CLEAR);
  line(0, title); line(2, l2); line(3, l3); line(4, l4);
  command(CMD_STATUS);
}
// The priming and offline text is what Jandy's simulator (REV T.0.1) sends, the rest is from onetouch.c.
static void pump_page(const char *l2, const char *l3, const char *l4) {
  page("Equipment Status", l2, l3, l4);
  page("Jandy AquaLinkRS", "", "", ""); // Leaving the status pages turns off any pump that wasn't on them
}

static void expect(const char *what, int rpm, int watts, panel_vsp_status status) {
  pump_detail *p = &aq.pumps[0];
  if (p->rpm != rpm || p->watts != watts || p->pStatus != status) {
    printf("FAIL %s: %d rpm %d watts status %d, want %d %d %d\n", what, p->rpm, p->watts, p->pStatus, rpm, watts, status);
    exit(1);
  }
}

int main(void) {
  aq.num_pumps = 1;
  aq.pumps[0] = (pump_detail){.pumpID = 0x78, .pumpIndex = 1, .prclType = JANDY, .pumpType = EPUMP, .button = &button, .pStatus = PS_OFF};

  aq.pumps[0].rpm = aq.pumps[0].watts = TEMP_UNKNOWN;
  pump_page("Jandy ePUMP   1 ", " *** Priming ***", "     Watts: 1309");
  expect("priming", 0, 1309, PS_PRIMING);
  pump_page("Jandy ePUMP   1 ", "     RPM: 1750  ", "     Watts: 330 ");
  pump_page("Jandy ePUMP   1 ", " *** Priming ***", "     Watts: 0   ");
  expect("priming after running", 0, 0, PS_PRIMING);

  _aqconfig_.read_RS485_devmask = READ_RS485_JAN_PUMP;
  aq.pumps[0].rpm = 2500; aq.pumps[0].watts = 1309; // From the pump's replies
  pump_page("Jandy ePUMP   1 ", " *** Priming ***", "     Watts: 0   ");
  expect("priming, reading the pump", 2500, 1309, PS_PRIMING);
  aq.pumps[0].prclType = PENTAIR;
  pump_page("Intelliflo VS 1 ", " *** Priming ***", "     Watts: 100 ");
  expect("priming, reading only the other make", 0, 100, PS_PRIMING);
  aq.pumps[0].prclType = JANDY;
  aq.pumps[0].pumpID = NUL;
  pump_page("Jandy ePUMP   1 ", " *** Priming ***", "     Watts: 1309");
  expect("priming, no pump ID to read", 0, 1309, PS_PRIMING);
  aq.pumps[0].pumpID = 0x78;

  pump_page("Jandy ePUMP   1 ", "     RPM: 1750  ", "     Watts: 330 ");
  expect("running", 1750, 330, PS_OK);
  pump_page("Jandy ePump   1 ", "   (Offline)    ", "");
  expect("offline", 0, 0, PS_OFFLINE);
  pump_page("Jandy ePUMP   1 ", "     RPM: 1750  ", "     Watts: 330 ");
  expect("running again", 1750, 330, PS_OK);
  pump_page("Jandy ePUMP   1 ", "(Priming Error) ", "");
  expect("priming error", 0, 0, PS_ERROR);

  pump_page("Jandy ePUMP   1 ", "     RPM: 1750  ", "     Watts: 330 ");
  pump_page("Jandy ePUMP   2 ", " *** Priming ***", "     Watts: 0   ");
  expect("only another pump on the pages", 0, 0, PS_OFF);
  pump_page("Jandy ePUMP   1 ", "     RPM: 1750  ", "     Watts: 330 ");
  pump_page("  Filter Pump   ", "", "");
  expect("no pump on the pages", 0, 0, PS_OFF);

  printf("ok: pump state follows the OneTouch page\n");
  return 0;
}
