#pragma once
#include <stdbool.h>

#include "soc/soc_caps.h"

#define ANALOG_MAX_RAW ((1 << SOC_ADC_RTC_MAX_BITWIDTH) - 1)   /* ESP32-S2: 13 bit, ESP32-S3: 12 bit */

void analog_init(int gpio);             /* any ADC pin; 0 = off */
void analog_poll(void);                 /* read the analog pin now (averaged) */
bool analog_get(int *raw, int *mv);     /* last value; false if never read; mv = -1 without calibration */
