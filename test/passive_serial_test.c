// A streamed packet mustn't get between a real question and the reply to it. Pipes stand in for both ports.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "aq_serial.c"

struct aqconfig _aqconfig_;
void LOG(logmask_t from, int level, const char *format, ...) {}
int getLogLevel(logmask_t from) { return LOG_ERR; }

static int real[2], passive;

static void put(int fd, unsigned char dest, unsigned char cmd) {
  unsigned char p[] = {DLE, STX, dest, cmd, 0, DLE, ETX};
  p[4] = DLE + STX + dest + cmd;
  write(fd, p, sizeof p);
}

static void *reply_late(void *arg) { usleep(10 * 1000); put(real[1], DEV_MASTER, 0x1f); return NULL; }
static void *question_late(void *arg) { usleep(10 * 1000); put(real[1], 0x78, 0x45); return NULL; }

static void expect(const char *what, unsigned char dest, unsigned char cmd) {
  unsigned char p[AQ_MAXPKTLEN];
  int rc = get_packet(real[0], p);
  if (rc <= 0 || p[PKT_DEST] != dest || p[PKT_CMD] != cmd) {
    printf("FAIL %s: got to 0x%02hhx cmd 0x%02hhx (%d), want to 0x%02hhx cmd 0x%02hhx\n", what, p[PKT_DEST], p[PKT_CMD], rc, dest, cmd);
    exit(1);
  }
}

int main(void) {
  char fifo[] = "/tmp/passive_serial_test.XXXXXX";
  mktemp(fifo); mkfifo(fifo, 0600); pipe(real);
  passive = open(fifo, O_RDWR);
  _aqconfig_.passive_serial_port = fifo;
  _aqconfig_.device_id = 0x0a;

  put(real[1], 0x78, 0x45);
  put(passive, 0x40, CMD_STATUS); put(passive, DEV_MASTER, CMD_ACK);
  pthread_t t; pthread_create(&t, NULL, reply_late, NULL);
  expect("real question", 0x78, 0x45);
  unlink(fifo); // Open by now
  expect("its reply, 10 ms later", DEV_MASTER, 0x1f);
  expect("streamed question", 0x40, CMD_STATUS);
  expect("streamed reply", DEV_MASTER, CMD_ACK);
  pthread_join(t, NULL);

  // Nobody answers: the streamed packets still get their turn.
  put(real[1], 0x78, 0x45);
  put(passive, 0x40, CMD_STATUS);
  expect("question without a reply", 0x78, 0x45);
  expect("streamed after no reply", 0x40, CMD_STATUS);

  // No wait after a question for AqualinkD.
  put(real[1], _aqconfig_.device_id, CMD_STATUS);
  expect("question for us", _aqconfig_.device_id, CMD_STATUS);
  put(passive, 0x40, CMD_STATUS);
  pthread_create(&t, NULL, question_late, NULL);
  expect("streamed straight after it", 0x40, CMD_STATUS);
  expect("next real question", 0x78, 0x45);
  pthread_join(t, NULL);

  // Nor after a real reply.
  put(real[1], DEV_MASTER, 0x1f);
  expect("real reply", DEV_MASTER, 0x1f);
  put(passive, 0x40, CMD_STATUS);
  pthread_create(&t, NULL, question_late, NULL);
  expect("streamed straight after a reply", 0x40, CMD_STATUS);
  expect("real question after that", 0x78, 0x45);
  pthread_join(t, NULL);

  printf("ok: streamed packets wait for the real reply\n");
  return 0;
}
