#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "shared.h"

typedef struct {
    uint32_t mode;          /* MODE_OFF / MODE_AUTO */
    uint32_t debounce_ms;
    uint32_t check_ms;      /* shutdown condition: no pressure this long -> pump off */
    uint32_t max_run_ms;    /* 0 = no limit */
    uint32_t pause_ms;      /* restart after a shutdown; 0 = wait for a manual start */
    uint32_t adc_min_mv;    /* GPIO13 level below this -> pump off; 0 = off */
    uint32_t adc_delay_ms;  /* ... for this long */
} pump_config_t;

/* Pin wiring of the pump (RTC GPIO 1..21 except 19/20; 0 = not wired) */
typedef struct {
    uint32_t pressure;   /* hydrophore pressure switch input */
    uint32_t button;     /* start button input */
    uint32_t pump;       /* pump relay output */
    uint32_t state;      /* state input (reported only) */
    uint32_t flags;      /* PF_* (active levels, pull-ups/downs) */
    uint32_t adc;        /* analog level input (any ADC pin), 0 = none */
} pump_pins_t;

typedef struct {
    bool     alive;          /* heartbeat is moving */
    uint32_t heartbeat;
    uint32_t uptime_ms;
    uint32_t inputs;         /* IN_* bits */
    uint32_t pump_on;
    uint32_t phase;          /* PHASE_* */
    uint32_t phase_ms;       /* time in the current phase */
    uint32_t no_pressure_ms; /* RUN: time without pressure */
    uint32_t pause_left_ms;  /* STOPPED: time to the automatic restart */
    uint32_t start_reason;   /* START_* */
    uint32_t stop_reason;    /* STOP_* */
    uint32_t starts;
    uint32_t dry_count;      /* shutdowns by the no-pressure condition */
    uint32_t low_level_ms;   /* RUN: time below adc_min_mv */
    uint32_t low_count;      /* shutdowns by the low-level condition */
    bool     adc_fresh;      /* the ULP gets fresh analog values */
    uint32_t total_on_s;     /* time with the pump enabled */
    pump_config_t active;    /* config the ULP is really using */
} pump_status_t;

/* At boot: start the ULP, or attach to it if it survived a main-CPU reboot.
 * Returns true if it was already running. */
bool ulp_link_init(void);
/* The pump module's settings and pins; returns true if this boot attached. */
bool ulp_link_start(const pump_config_t *cfg, const pump_pins_t *pins);
void ulp_link_stop(void);   /* pump module removed: pins released, the ULP keeps running */

/* Watchdog of the main CPU: feed while healthy; no feed for ms -> chip reset (0 = off). */
void ulp_link_feed_main(void);
void ulp_link_set_wdt(uint32_t ms);
uint32_t ulp_link_wdt_fired(void);    /* total ULP resets if the last reset was one (clears it), else 0 */
uint32_t ulp_link_wdt_resets(void);
/* Square wave on an RTC GPIO (0 = off), half period in ms */
void ulp_link_apply_pending(void);   /* what modules asked before the ULP was up */
void ulp_link_set_square(uint32_t pin, uint32_t half_ms);
uint32_t ulp_link_square_pin(void);
bool ulp_link_running(void);

/* TRIAC phase control (S2 / S3): zero-cross input and gate output on RTC GPIOs */
typedef struct {
    uint32_t zc, gate;      /* 0 = off */
    uint32_t flags;         /* TRF_* */
    uint32_t steps;         /* graduations in a half period */
    float    hz;            /* mains frequency, 50 */
    float    tol;           /* accepted deviation of the frequency, 0.1 = 10 % */
    float    sync_s;        /* good pulses this long before the gate works */
} triac_cfg_t;

typedef struct {
    uint32_t state;         /* TR_* */
    uint32_t edges, fires, losses, noise;
    float    freq;          /* measured mains frequency, Hz (0 = no pulses) */
} triac_status_t;

void ulp_link_set_triac(const triac_cfg_t *t);   /* NULL = off, pins released */
void ulp_link_triac_level(uint32_t open_steps);
/* every 10 ms while the module runs: measures the ULP clock against ours */
void ulp_link_triac_tick(void);
void ulp_link_triac_status(triac_status_t *st);

esp_err_t ulp_link_set_config(const pump_config_t *cfg);
/* code = CMD_*; returns ESP_ERR_INVALID_STATE if the ULP rejected it */
esp_err_t ulp_link_command(uint32_t code, uint32_t arg);
void ulp_link_status(pump_status_t *st);
void ulp_link_feed_adc(uint32_t mv);
esp_err_t ulp_link_set_pins(const pump_pins_t *p);   /* re-wire on the fly */
void ulp_link_active_pins(pump_pins_t *p);           /* what the ULP really uses */   /* GPIO13 level for the low-level condition */

bool ulp_link_attached(void);   /* true if this boot attached to a running ULP */

const char *ulp_phase_str(uint32_t phase);
const char *ulp_start_str(uint32_t why);
const char *ulp_stop_str(uint32_t why);
const char *ulp_mode_str(uint32_t mode);
