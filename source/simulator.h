#ifndef SIMULATOR_H_
#define SIMULATOR_H_

#include <stdbool.h>

typedef void (*sim_replay_cb_t)(struct aqualinkdata *aqdata, void *ctx);

bool processSimulatorPacket(unsigned char *packet_buffer, int packet_length, struct aqualinkdata *aqdata);
bool pop_simulator_packet(struct aqualinkdata *aqdata);
void replay_simulator_cache(struct aqualinkdata *aqdata, sim_replay_cb_t send_cb, void *ctx);
//unsigned char pop_simulator_cmd(struct aqualinkdata *aq_data);
unsigned char pop_simulator_cmd(unsigned char receive_type);
unsigned char pop_iaqtouch_simulator_cmd(unsigned char receive_type);
int simulator_cmd_length();
//bool push_simulator_cmd(unsigned char cmd);
void simulator_send_cmd(unsigned char cmd);
void simulator_send_text(const char *text);
int pop_simulator_ctrl_cmd(unsigned char *out_buf, int max_len);

bool start_simulator(struct aqualinkdata *aqdata, emulation_type type);
bool stop_simulator(struct aqualinkdata *aqdata);

bool is_simulator_packet(struct aqualinkdata *aqdata, unsigned char *packet, int packet_length);

#endif // SIMULATOR_H_