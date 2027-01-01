#define _GNU_SOURCE // strcasestr
// Host test of iaqtouch_status_secs: how often the iAQ Touch poll loop asks a pretend panel for its status page.
// Run: test/status_page_test.sh
#include <time.h>
static double clock_now = 5; // seconds since boot
static int test_clock(clockid_t id, struct timespec *ts) { ts->tv_sec = (time_t)clock_now; ts->tv_nsec = 0; return 0; }
#define clock_gettime test_clock
#include "../source/iaqtouch.c"

#define POLL_SECS 0.4

struct aqconfig _aqconfig_;
static struct aqualinkdata aq;
static aqled pump_led = {.state = ON};
static aqkey pump_button = {.led = &pump_led};
static unsigned char key;       // waiting to go out with the next ack
static bool programming = false;
static int reads = 0, stuck = 0;
static int lose_devices = 0;    // the panel ignores this many devices page requests
static int lose_requests = 0;   // the panel ignores this many status page requests

// The rest of AqualinkD, as far as this path calls it.
void LOG(const logmask_t from, const int msg_level, const char *format, ...) { if (msg_level == LOG_ERR) stuck++; }
int getLogLevel(logmask_t from) { return LOG_ERR; }
int PANEL_SIZE() { return 16; }
bool in_programming_mode(struct aqualinkdata *aqdata) { return programming; }
bool in_iaqt_programming_mode(struct aqualinkdata *aqdata) { return programming; }
void kick_aq_program_thread(struct aqualinkdata *aqdata, emulation_type source_type) {}
void set_iaq_cansend(bool cansend) {}
bool iaqt_queue_cmd(unsigned char cmd) { if (key != NUL) return false; key = cmd; return true; }
int rsm_strcmp(const char *haystack, const char *needle) { return strstr(haystack, needle) ? 0 : 1; }
char *rsm_strncasestr(const char *haystack, const char *needle, size_t length) { return strcasestr(haystack, needle); }

static void send(unsigned char cmd, unsigned char page) {
  unsigned char p[] = {0x10,0x02,0x33,cmd,page,0x00,0x00,0x00,0x00,0x00,0x10,0x03};
  process_iaqtouch_packet(p, sizeof(p), &aq);
}
static void load(unsigned char page) { send(CMD_IAQ_PAGE_START, page); send(CMD_IAQ_PAGE_END, 0); }

static void poll(void) {
  unsigned char pressed = key;
  key = NUL;
  if (pressed == KEY_IAQTCH_STATUS && lose_requests > 0) {
    lose_requests--;
  } else if (pressed == KEY_IAQTCH_STATUS) {
    // The page itself has no pumps on it, which AqualinkD takes as off, so put back what the test set.
    int rpm0 = aq.pumps[0].rpm, rpm1 = aq.pumps[1].rpm;
    reads++;
    load(IAQ_PAGE_STATUS);
    aq.pumps[0].rpm = rpm0;
    aq.pumps[1].rpm = rpm1;
  } else if (pressed == KEY_IAQTCH_HOME) {
    load(IAQ_PAGE_HOME);
  } else if (pressed == KEY_IAQTCH_HOMEP_KEY08 && lose_devices > 0) {
    lose_devices--;
  } else if (pressed == KEY_IAQTCH_HOMEP_KEY08) {
    load(IAQ_PAGE_DEVICES);
  }
  send(CMD_IAQ_POLL, 0);
  clock_now += POLL_SECS;
}
static int reads_in(int secs) { reads = 0; for (double end = clock_now + secs; clock_now < end;) poll(); return reads; }
static void expect(const char *what, int got, int least, int most) {
  if (got < least || got > most) { printf("FAIL %s: %d, expected %d to %d\n", what, got, least, most); exit(1); }
}

int main(void) {
  aq.num_pumps = 2;
  aq.pumps[0].button = aq.pumps[1].button = &pump_button;
  aq.pumps[0].rpm = 2500;

  load(IAQ_PAGE_HOME);
  expect("reads in 10 min, not set", reads_in(600), 30, 36);

  _aqconfig_.iaqtouch_status_secs = 300;
  reads_in(60);
  expect("reads in an hour at one speed", reads_in(3600), 11, 12);

  aq.pumps[0].rpm = 1750;
  expect("reads in the 10 s after the speed changes", reads_in(10), 1, 1);
  expect("reads in the 30 s after that", reads_in(30), 1, 1);
  expect("reads in the 3 min after that", reads_in(180), 0, 0);

  aq.pumps[1].rpm = 2500;
  expect("reads in the 10 s after another pump's speed changes", reads_in(10), 1, 1);
  reads_in(60);

  pump_led.state = OFF;
  expect("reads in the 10 s after a pump is turned off, its speed not known yet", reads_in(10), 1, 1);
  expect("reads in the 30 s after that", reads_in(30), 1, 1);
  reads_in(60);
  pump_led.state = ON;
  expect("reads in the 10 s after a pump is turned on", reads_in(10), 1, 1);
  reads_in(60);

  for (int i = reads = 0; i < 1500; i++) { aq.pumps[0].rpm++; poll(); } // 10 min
  expect("reads in 10 min of a speed that never settles", reads, 30, 36);
  reads_in(60);

  programming = true; reads_in(10); programming = false;
  expect("reads in the 30 s after programming", reads_in(30), 1, 2);

  reads_in(60);
  delay_iaqTouch4lightProgramming();
  aq.pumps[0].rpm = 2750;
  expect("reads in the 40 s after a light is programmed", reads_in(40), 0, 0);
  reads_in(60);

  expect("errors logged", stuck, 0, 0);
  lose_requests = 1;
  while (lose_requests > 0) poll();
  expect("reads in the 30 s after a request is lost", reads_in(30), 1, 1);

  lose_devices = 1;
  while (lose_devices > 0) poll();
  reads_in(100);
  expect("back on the devices page after its request is lost", _currentPage, IAQ_PAGE_DEVICES, IAQ_PAGE_DEVICES);

  printf("ok: status page read as often as it should be\n");
  return 0;
}
