/*
 * Zap Wizzarding: power channels (loads on GPIO pins) for solar / battery systems.
 *
 * Each channel: name, GPIO, relay level (active high/low), priority.
 * What a channel wants (requested):
 *   timer running  -> ON until it expires
 *   manual override (app) -> as set; a schedule change clears the override
 *   schedule (daily on/off time) -> ON inside the window
 *   otherwise      -> the manual state
 * Load shedding by voltage (battery / panel on an ADC pin through a divider):
 *   voltage below low_mv  -> LOW priority channels off
 *   voltage below high_mv -> HIGH priority channels off too
 *   ABSOLUTE priority channels are never shed
 *   return when the voltage is above threshold + hysteresis.
 * Outputs are held across reboots / updates (RTC GPIO hold + RTC memory), and
 * manual states survive power loss (NVS).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "cJSON.h"

#define ZAP_MAX_CH 8

typedef enum { PRIO_LOW = 0, PRIO_HIGH = 1, PRIO_ABSOLUTE = 2 } zap_prio_t;

typedef struct {
    char     name[16];
    uint8_t  used;
    uint8_t  pin;          /* RTC GPIO 1..21 */
    uint8_t  active_low;   /* relay switches on at 0 */
    uint8_t  priority;     /* zap_prio_t */
    uint8_t  sched_on;     /* daily schedule enabled */
    uint8_t  _pad;
    uint16_t on_min;       /* minute of day */
    uint16_t off_min;
} zap_ch_cfg_t;

/* Input buttons (or any switch / sensor contact) acting on channels */
#define ZAP_MAX_BTN 4
typedef enum { BTN_TOGGLE = 0, BTN_ON, BTN_OFF, BTN_TIMER, BTN_ALL_OFF, BTN_SCREEN, BTN_ACTIONS } zap_btn_action_t;
typedef struct {
    uint8_t  used;
    uint8_t  pin;
    uint8_t  active_high;  /* pressed = 1 (else pressed = 0, to GND) */
    uint8_t  pull;         /* 0 none, 1 pull-up, 2 pull-down */
    uint8_t  action;       /* zap_btn_action_t */
    uint8_t  target;       /* channel index */
    uint16_t minutes;      /* BTN_TIMER */
} zap_btn_cfg_t;

typedef struct {
    uint32_t adc_pin;       /* ADC1 GPIO 1..10, 0 = no voltage measurement */
    uint32_t divider_x1000; /* voltage = adc_mV * divider / 1000 */
    uint32_t low_mv;        /* below: shed LOW priority; 0 = off */
    uint32_t high_mv;       /* below: shed HIGH priority too; 0 = off */
    uint32_t hyst_mv;       /* return above threshold + this */
    uint32_t delay_ms;      /* below a threshold this long before shedding */
    uint32_t volt_src;      /* 0 = ADC pin, 1 = battery voltage from the inverter */
} zap_power_cfg_t;

void zap_init(void);        /* first thing at boot: restores the outputs */
void zap_start(void);       /* control task */

bool zap_pin_allowed(int pin, int except_ch);
bool zap_output_pin_ok(int pin);   /* a GPIO a channel may drive */
esp_err_t zap_switch(int ch, bool on);
esp_err_t zap_timer(int ch, uint32_t seconds);   /* on for seconds; 0 = cancel */
void zap_config_changed(void);                    /* settings changed: re-apply */
void zap_release_outputs(void);                   /* factory reset: all off, holds released */

const char *zap_btn_action_str(int a);
int zap_btn_action_parse(const char *s);   /* -1 unknown */
void zap_buttons_json(cJSON *arr);         /* config + live state */

/* Pin plan: checks a whole candidate configuration (all channels, buttons, voltage
 * input, inverter COM port, OLED); NULL = fine, else a message naming the conflict. */
struct settings;
const char *zap_pins_check(const struct settings *cand);
cJSON *zap_pins_json(void);

cJSON *zap_status_json(void);
cJSON *zap_config_json(void);

/* For the display */
typedef struct {
    int      mv;          /* measured voltage, -1 = none */
    int      shed;        /* 0 none, 1 low shed, 2 high shed */
    bool     on[ZAP_MAX_CH];
    bool     shed_ch[ZAP_MAX_CH];
} zap_brief_t;
void zap_brief(zap_brief_t *b);
const char *zap_prio_str(int p);
