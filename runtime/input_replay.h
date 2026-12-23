#pragma once
#include <stdint.h>

int input_replay_record(const char *path);
int input_replay_play(const char *path);
int input_replay_recording(void);
void input_replay_stop_recording(void);
void input_replay_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
