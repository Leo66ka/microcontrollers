#pragma once
#include <stdbool.h>
#include <stdint.h>

void clock_init(void);                                    /* apply the saved time zone */
void clock_on_network_up(void);                           /* start SNTP once */
void clock_set(int64_t epoch_ms, int32_t tz_offset_min);  /* from the app */
bool clock_valid(void);
