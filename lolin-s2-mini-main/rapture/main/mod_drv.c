#include <stdio.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "board.h"
#include "mod_drv.h"

/* every driver (mod_sense.c, mod_act.c, mod_lcd.c, mod_input.c, mod_proto.c, mod_time.c, mod_link.c) */
extern const mod_drv_t DRV_DS18B20, DRV_DHT, DRV_I2C_ENV, DRV_DISTANCE, DRV_CURRENT;
extern const mod_drv_t DRV_SERVO, DRV_BUZZER, DRV_STEPPER, DRV_LCD;
extern const mod_drv_t DRV_ENCODER, DRV_SMART_BUTTON, DRV_KEYPAD, DRV_TOUCH;
extern const mod_drv_t DRV_UART_LINK, DRV_MODBUS, DRV_IR, DRV_I2C_SCAN, DRV_DMX;
extern const mod_drv_t DRV_SCHEDULE, DRV_CYCLE, DRV_SUN, DRV_SLEEP, DRV_TIMERS;
extern const mod_drv_t DRV_REMOTE, DRV_BUS, DRV_ULP_SQUARE, DRV_TRIAC;
extern const mod_drv_t DRV_MATH, DRV_COUNTER, DRV_PID, DRV_THERMOSTAT;

static const mod_drv_t *const DRIVERS[] = {
    &DRV_DS18B20, &DRV_DHT, &DRV_I2C_ENV, &DRV_DISTANCE, &DRV_CURRENT,
    &DRV_SERVO, &DRV_BUZZER, &DRV_STEPPER, &DRV_TRIAC, &DRV_LCD,
    &DRV_ENCODER, &DRV_SMART_BUTTON, &DRV_KEYPAD, &DRV_TOUCH,
    &DRV_UART_LINK, &DRV_MODBUS, &DRV_IR, &DRV_I2C_SCAN, &DRV_DMX,
    &DRV_TIMERS, &DRV_SCHEDULE, &DRV_CYCLE, &DRV_SUN, &DRV_SLEEP,
    &DRV_REMOTE, &DRV_BUS, &DRV_ULP_SQUARE,
    &DRV_MATH, &DRV_COUNTER, &DRV_PID, &DRV_THERMOSTAT,
};

const mod_drv_t *mod_drv_find(const char *type)
{
    for (size_t i = 0; type && i < sizeof(DRIVERS) / sizeof(DRIVERS[0]); i++) {
        if (!strcmp(DRIVERS[i]->type, type)) return DRIVERS[i];
    }
    return NULL;
}

/* ------------------------------------------------------------------ helpers */

/* "a.b" reaches into nested objects: {"pull":{"a":"up"}} */
static cJSON *item(const mod_cfg_t *m, const char *k)
{
    const char *dot = strchr(k, '.');
    if (!dot) return cJSON_GetObjectItem(m->p, k);
    char head[32];
    size_t n = (size_t)(dot - k) < sizeof(head) - 1 ? (size_t)(dot - k) : sizeof(head) - 1;
    memcpy(head, k, n);
    head[n] = 0;
    cJSON *o = cJSON_GetObjectItem(m->p, head);
    return cJSON_IsObject(o) ? cJSON_GetObjectItem(o, dot + 1) : NULL;
}

double drv_num(const mod_cfg_t *m, const char *k, double def)
{
    cJSON *v = item(m, k);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

bool drv_bool(const mod_cfg_t *m, const char *k, bool def)
{
    cJSON *v = item(m, k);
    return cJSON_IsBool(v) ? cJSON_IsTrue(v) : cJSON_IsNumber(v) ? v->valuedouble != 0 : def;
}

const char *drv_str(const mod_cfg_t *m, const char *k, const char *def)
{
    cJSON *v = item(m, k);
    return cJSON_IsString(v) ? v->valuestring : def;
}

int drv_gpio(const mod_cfg_t *m, const char *k)
{
    cJSON *v = item(m, k);
    return cJSON_IsNumber(v) && v->valuedouble > 0 ? (int)v->valuedouble : -1;
}

int drv_gpios(const mod_cfg_t *m, const char *k, int *out, int max)
{
    cJSON *a = item(m, k), *it;
    int n = 0;
    cJSON_ArrayForEach(it, a) {
        if (n < max && cJSON_IsNumber(it) && it->valuedouble > 0) out[n++] = (int)it->valuedouble;
    }
    return n;
}

int drv_signal(const cfg_t *c, const mod_cfg_t *m, const char *k)
{
    const char *id = drv_str(m, k, NULL);
    for (int i = 0; id && id[0] && i < c->nsignals; i++) {
        if (!strcmp(c->signals[i].id, id)) return i;
    }
    return -1;
}

int drv_pin(const cfg_t *c, const mod_cfg_t *m, const char *k, pin_type_t t)
{
    int g = drv_gpio(m, k);
    for (int i = 0; g > 0 && i < c->npins; i++) {
        if (c->pins[i].type == t && c->pins[i].gpio[0] == g) return i;
    }
    /* only one entry of that type: take it even when the module does not name it */
    int found = -1, n = 0;
    for (int i = 0; g <= 0 && i < c->npins; i++) {
        if (c->pins[i].type == t) { found = i; n++; }
    }
    return n == 1 ? found : -1;
}

static char s_msg[96];

const char *drv_check_gpio(const mod_cfg_t *m, const char *k, bool need, bool output, bool rtc, bool adc)
{
    int g = drv_gpio(m, k);
    if (g < 0) {
        if (!need) return NULL;
        snprintf(s_msg, sizeof(s_msg), "choose a GPIO (%s)", k);
        return s_msg;
    }
    if (!board_pin_exists(g)) { snprintf(s_msg, sizeof(s_msg), "GPIO%d is not on the board", g); return s_msg; }
    if (board_reserved_reason(g)) { snprintf(s_msg, sizeof(s_msg), "GPIO%d is reserved (%s)", g, board_reserved_reason(g)); return s_msg; }
    if (output && board_pin_input_only(g)) { snprintf(s_msg, sizeof(s_msg), "GPIO%d is input only", g); return s_msg; }
    if (rtc && !board_pin_is_rtc(g)) { snprintf(s_msg, sizeof(s_msg), "GPIO%d is not an RTC pin", g); return s_msg; }
    if (adc && board_pin_adc(g) != 1) {
#if CONFIG_IDF_TARGET_ESP32
        snprintf(s_msg, sizeof(s_msg), "GPIO%d: needs ADC1 (GPIO32-39)", g);
#else
        snprintf(s_msg, sizeof(s_msg), "GPIO%d: needs ADC1 (GPIO1-10)", g);
#endif
        return s_msg;
    }
    return NULL;
}

int drv_add_gpio(int *out, int n, int max, int g)
{
    if (g > 0 && n < max) out[n++] = g;
    return n;
}

void *drv_alloc(size_t size)
{
    void *p = heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, size);
}
