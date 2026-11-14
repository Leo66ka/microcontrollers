/*
 * Signals: named values that drive outputs (cfg.h). Every 10 ms: read inputs,
 * compute each signal from its source (manual / pin / another signal through
 * an operator / a module), then drive every bound output. Several signals on
 * the same pin: on while any of them is on (PWM: the highest duty).
 * Manual values are kept across reboots (NVS).
 */
#pragma once
#include <stdbool.h>
#include "cfg.h"
#include "cJSON.h"

void sig_init(void);
void sig_pause(void);                  /* cfg.c: before the hardware changes */
void sig_apply(const cfg_t *c);        /* new preset; resumes */

float sig_value(int i);                /* current value (bool signals: 0 / 1) */
bool  sig_on(int i);
const char *sig_set(const char *id, float value);   /* manual signals; NULL = ok (waits for the signal task) */
/* For modules (they run with the module lock held): never waits, the signal
 * task takes the value on its next tick (manual signals only). */
void sig_post(int index, float value);
uint32_t sig_changes(void);            /* increments when a shown signal changes (screen wake) */
uint32_t sig_switches(void);           /* increments when an on/off signal flips */

cJSON *sig_json(void);                 /* [{id, name, icon, unit, kind, value, on, src, ...}] */
