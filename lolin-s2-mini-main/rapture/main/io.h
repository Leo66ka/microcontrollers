/*
 * Pin drivers for the preset's pins (cfg.h): inputs with debounce, outputs,
 * PWM and RGB (LEDC), ADC with averaging + calibration + multiplier, WS2812
 * strips (RMT, used by fx.c). Pins are addressed by their index in cfg->pins.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cfg.h"
#include "led_strip.h"

void io_init(void);
void io_apply(const cfg_t *old, const cfg_t *nw);   /* release old pins, set up new ones */
void io_poll(uint32_t dt_ms);                      /* debounce inputs, sample ADCs */

bool  io_in(int pin);                 /* debounced, logical (active level = true) */
bool  io_adc(int pin, float *value, int *mv);      /* scaled value (mul/offset) + raw mV; false = no reading */
void  io_out(int pin, bool on);       /* logical level */
void  io_pwm(int pin, float duty);    /* 0..1, active_low handled */
void  io_rgb(int pin, uint32_t rgb);  /* 0xRRGGBB, scaled 0..255 per channel */
led_strip_handle_t io_strip(int pin); /* NULL if not set up */

/* live state for the app */
cJSON *io_state_json(void);
