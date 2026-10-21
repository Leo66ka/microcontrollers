/*
 * LED engine for WS2812 strips and matrices (and the look of single LEDs).
 *
 * Every frame (~33 fps) each strip is painted in layers, bottom to top:
 *   1. the strip's base effect (preset)
 *   2. segments painted by bound signals (on: fx / color, off: fx_off / nothing)
 *   3. a live effect sent from the app (whole strip or a segment)
 *   4. live pixels sent from the app (drawing, frames over the WebSocket)
 * Black (#000000) is transparent in a layer: what is below shows through.
 * Matrices (width x height, optionally serpentine) get 2D effects: text,
 * images / animations, plasma, rain, fire.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cfg.h"
#include "cJSON.h"

void fx_init(void);
void fx_pause(void);
void fx_apply(const cfg_t *c);    /* resumes */

/* look of a single LED / output pin for an effect at time t: color + level 0..1 */
void fx_single(const fx_t *fx, uint32_t t_ms, float value, uint32_t *rgb, float *level);

/* live layers, pin = index in cfg.pins of a ws2812 strip; hold_ms 0 = until cleared */
const char *fx_live(int pin, const fx_t *fx, int from, int len, uint32_t hold_ms);
const char *fx_pixels(int pin, int from, const uint8_t *rgb, size_t count, uint32_t hold_ms);
const char *fx_clear(int pin);    /* both live layers */

cJSON *fx_frame_json(int pin);    /* what the strip shows now (for the app preview) */
cJSON *fx_list_json(void);        /* effect names + which need a matrix */
