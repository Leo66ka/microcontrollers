#pragma once
#include <stdbool.h>

#define ANALOG_MAX_RAW 8191   /* ESP32-S2 ADC: 13 bit */

void analog_init(int gpio);             /* any ADC pin; 0 = off */
void analog_poll(void);                 /* read the analog pin now (averaged) */
bool analog_get(int *raw, int *mv);     /* last value; false if never read; mv = -1 without calibration */
