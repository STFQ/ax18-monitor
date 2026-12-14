#ifndef SECOND_SAMPLE_H
#define SECOND_SAMPLE_H

#include <stdint.h>

int second_sample_start(void);
int second_sample_latest(int rtt_us[2]);
uint64_t second_sample_emit(void (*emit)(const char *, ...));
void second_sample_ack(uint64_t through);

#endif
