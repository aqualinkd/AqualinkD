// Host test of water temperatures over the RS Serial Adapter (serialadapter.c): a reply with 0x02 before the value means the
// panel has no reading, which is unknown and not 0 degrees.
// Run: test/rssa_temp_test.sh
#include "../source/serialadapter.c"

struct aqconfig _aqconfig_;
void LOG(const logmask_t from, const int msg_level, const char *format, ...) {}
void queueGetProgramData(emulation_type source_type, struct aqualinkdata *aqdata) {}
int PANEL_SIZE() { return 8; }
int sprintFrame(char *buff, int buff_size, const unsigned char *packet_buffer, int packet_length) { return 0; }

static struct aqualinkdata aq;

int main(void) {
  const struct { unsigned char id; int *temp; const char *name; } temps[] = {
    {RS_SA_POOLTMP, &aq.pool_temp, "pool"}, {RS_SA_SPATMP, &aq.spa_temp, "spa"}};
  const struct { unsigned char status, value; int want; } replies[] = {
    {0x02, 0x00, TEMP_UNKNOWN}, {0x00, 0x41, 65}, {0x02, 0x00, TEMP_UNKNOWN}, {0x00, 0x00, 0}};
  int failed = 0;

  for (int t = 0; t < 2; t++) {
    *temps[t].temp = TEMP_UNKNOWN;
    for (int r = 0; r < 4; r++) {
      unsigned char p[] = {0x10,0x02,0x48,0x13,temps[t].id,replies[r].status,replies[r].value,0x00,0x00,0x10,0x03};
      process_rssadapter_packet(p, sizeof(p), &aq);
      if (*temps[t].temp != replies[r].want) {
        printf("FAIL %s, reply 0x%02x 0x%02x: temperature is %d, want %d\n", temps[t].name, replies[r].status, replies[r].value, *temps[t].temp, replies[r].want);
        failed++;
      }
    }
  }
  if (failed) return 1;
  printf("PASS\n");
  return 0;
}
