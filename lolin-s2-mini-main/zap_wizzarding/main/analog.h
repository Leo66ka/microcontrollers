#pragma once
#include <stdbool.h>

#define ANALOG_MAX_RAW 8191   /* ESP32-S2 ADC: 13 bit */

void analog_init(int gpio);              /* ADC1 pin 1..10; 0 = off */
void analog_poll(void);                  /* read now (averaged) */
bool analog_get(int *raw, int *mv);      /* last value at the pin; mv = -1 without calibration */
