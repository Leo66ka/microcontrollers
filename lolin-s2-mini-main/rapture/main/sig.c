#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "health.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "fx.h"
#include "io.h"
#include "mod.h"
#include "mod_impl.h"
#include "sig.h"

static const char *TAG = "sig";

#define TICK_MS 10

static SemaphoreHandle_t s_lock;
static const cfg_t *s_cfg;
static float s_val[CFG_MAX_SIGNALS];
static bool s_on[CFG_MAX_SIGNALS];
static float s_manual[CFG_MAX_SIGNALS];
static uint32_t s_changes;
static uint32_t s_switches;   /* on/off signals flipped (relay switched ...) */
static int64_t s_dirty_us;   /* manual values changed: save to NVS after a quiet moment */

/* Values for manual signals asked for by modules (sig_post): they must not
 * wait for s_lock (a preset being applied holds it while it waits for the
 * modules: deadlock), so the signal task takes them over on its next tick. */
static portMUX_TYPE s_post_mux = portMUX_INITIALIZER_UNLOCKED;
static float s_post_val[CFG_MAX_SIGNALS];
static uint32_t s_post_mask;

/* per output pin, accumulated over all bindings every tick */
static bool s_acc_on[CFG_MAX_PINS];
static float s_acc_duty[CFG_MAX_PINS];
static uint32_t s_acc_rgb[CFG_MAX_PINS];
static bool s_acc_used[CFG_MAX_PINS];

/* ------------------------------------------------------------------ manual values in NVS */

typedef struct { char id[16]; float v; } man_t;

static void load_manual(const cfg_t *c)
{
    for (int i = 0; i < c->nsignals; i++) s_manual[i] = c->signals[i].init;
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READONLY, &h) != ESP_OK) return;
    man_t m[CFG_MAX_SIGNALS];
    size_t len = sizeof(m);
    if (nvs_get_blob(h, "rman", m, &len) == ESP_OK) {
        int n = (int)(len / sizeof(man_t));
        for (int k = 0; k < n; k++) {
            for (int i = 0; i < c->nsignals; i++) {
                if (!strncmp(c->signals[i].id, m[k].id, sizeof(m[k].id))) s_manual[i] = m[k].v;
            }
        }
    }
    nvs_close(h);
}

static void save_manual(void)
{
    const cfg_t *c = s_cfg;
    man_t m[CFG_MAX_SIGNALS];
    int n = 0;
    for (int i = 0; c && i < c->nsignals; i++) {
        if (c->signals[i].src != SRC_MANUAL) continue;
        memset(&m[n], 0, sizeof(m[n]));
        strncpy(m[n].id, c->signals[i].id, sizeof(m[n].id) - 1);
        m[n].v = s_manual[i];
        n++;
    }
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "rman", m, (size_t)n * sizeof(man_t));
    nvs_commit(h);
    nvs_close(h);
}

/* ------------------------------------------------------------------ evaluation */

static void eval(const cfg_t *c)
{
    for (int i = 0; i < c->nsignals; i++) {
        const sig_cfg_t *s = &c->signals[i];
        float v = s_val[i];
        bool on = s_on[i];
        switch (s->src) {
        case SRC_MANUAL:
            v = s_manual[i];
            on = v != 0;
            break;
        case SRC_MODULE:
            v = mod_out(s->src_mod, s->src_out);
            on = v != 0;
            break;
        case SRC_PIN: {
            const pin_cfg_t *p = &c->pins[s->src_pin];
            if (p->type == PIN_IN) {
                on = io_in(s->src_pin);
                v = on;
            } else {
                float x;
                if (io_adc(s->src_pin, &x, NULL)) v = x;
                on = v != 0;
            }
            break;
        }
        case SRC_SIGNAL: {
            float x = s_val[s->src_sig];   /* earlier signals: this tick, later ones: last tick */
            switch (s->op) {
            case OP_SAME: v = x; on = s_on[s->src_sig]; break;
            case OP_NOT: on = !s_on[s->src_sig]; v = on; break;
            case OP_SCALE: v = x * s->k; on = v != 0; break;
            case OP_GT: on = on ? x > s->k - s->hyst : x > s->k; v = on; break;
            case OP_LT: on = on ? x < s->k + s->hyst : x < s->k; v = on; break;
            }
            break;
        }
        }
        if (!s->is_value) v = on ? 1 : 0;
        if (s->show && (on != s_on[i] || (s->is_value && fabsf(v - s_val[i]) > 0.05f * fmaxf(1, fabsf(v))))) s_changes++;
        if (!s->is_value && on != s_on[i]) s_switches++;
        s_val[i] = v;
        s_on[i] = on;
    }
}

static float frac(float v, float lo, float hi)
{
    if (hi == lo) return v >= hi ? 1 : 0;
    float f = (v - lo) / (hi - lo);
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

static void drive(const cfg_t *c, uint32_t now_ms)
{
    memset(s_acc_used, 0, sizeof(s_acc_used));
    memset(s_acc_on, 0, sizeof(s_acc_on));
    memset(s_acc_duty, 0, sizeof(s_acc_duty));
    memset(s_acc_rgb, 0, sizeof(s_acc_rgb));
    for (int i = 0; i < c->nsignals; i++) {
        const sig_cfg_t *s = &c->signals[i];
        for (int b = 0; b < s->nbind; b++) {
            const bind_t *bd = &s->bind[b];
            const pin_cfg_t *p = &c->pins[bd->pin];
            bool on = s_on[i] ^ bd->inv;
            s_acc_used[bd->pin] = true;
            if (p->type == PIN_WS2812) continue;   /* fx.c paints strips */
            const fx_t *fx = on ? (bd->has_fx ? &bd->fx : NULL) : (bd->has_fx_off ? &bd->fx_off : NULL);
            uint32_t rgb = on ? bd->color : bd->color_off;
            float level = on ? 1 : 0;
            if (fx) fx_single(fx, now_ms, s_val[i], &rgb, &level);
            switch (p->type) {
            case PIN_OUT:
                s_acc_on[bd->pin] |= level >= 0.5f;
                break;
            case PIN_PWM: {
                float d = s->is_value && !fx ? frac(s_val[i], bd->vmin, bd->vmax) : level * bd->level / 100.0f;
                if (bd->inv && s->is_value && !fx) d = 1 - d;
                if (d > s_acc_duty[bd->pin]) s_acc_duty[bd->pin] = d;
                break;
            }
            case PIN_RGB:
                if (level > 0 && (rgb || !s_acc_rgb[bd->pin])) {
                    uint32_t r = (uint32_t)(((rgb >> 16) & 0xFF) * level), g = (uint32_t)(((rgb >> 8) & 0xFF) * level),
                             bl = (uint32_t)((rgb & 0xFF) * level);
                    s_acc_rgb[bd->pin] = r << 16 | g << 8 | bl;
                }
                break;
            default:
                break;
            }
        }
    }
    for (int p = 0; p < c->npins; p++) {
        if (!s_acc_used[p]) continue;   /* no signal on it: stays at its initial level */
        switch (c->pins[p].type) {
        case PIN_OUT: io_out(p, s_acc_on[p]); break;
        case PIN_PWM: io_pwm(p, s_acc_duty[p]); break;
        case PIN_RGB: io_rgb(p, s_acc_rgb[p]); break;
        default: break;
        }
    }
}

static void take_posts(const cfg_t *c)
{
    float v[CFG_MAX_SIGNALS];
    taskENTER_CRITICAL(&s_post_mux);
    uint32_t m = s_post_mask;
    s_post_mask = 0;
    memcpy(v, s_post_val, sizeof(v));
    taskEXIT_CRITICAL(&s_post_mux);
    for (int i = 0; m && i < c->nsignals; i++) {
        if (!(m >> i & 1) || c->signals[i].src != SRC_MANUAL) continue;
        float x = c->signals[i].is_value ? v[i] : (v[i] != 0);
        if (s_manual[i] != x) {
            s_manual[i] = x;
            s_dirty_us = esp_timer_get_time();
        }
    }
}

void sig_post(int i, float value)
{
    if (i < 0 || i >= CFG_MAX_SIGNALS) return;
    taskENTER_CRITICAL(&s_post_mux);
    s_post_val[i] = value;
    s_post_mask |= 1u << i;
    taskEXIT_CRITICAL(&s_post_mux);
}

static void sig_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    while (1) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TICK_MS));
        health_beat(HB_SIG);
        io_poll(TICK_MS);
        mod_tick(TICK_MS);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_cfg) {
            take_posts(s_cfg);
            eval(s_cfg);
            drive(s_cfg, (uint32_t)(esp_timer_get_time() / 1000));
            if (s_dirty_us && esp_timer_get_time() - s_dirty_us > 3000000) {
                s_dirty_us = 0;
                save_manual();
            }
        }
        xSemaphoreGive(s_lock);
    }
}

/* ------------------------------------------------------------------ api */

void sig_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    xTaskCreate(sig_task, "sig", 4096, NULL, 6, NULL);
}

void sig_pause(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_dirty_us) {
        s_dirty_us = 0;
        save_manual();   /* before the old ids go away */
    }
}

void sig_apply(const cfg_t *c)
{
    taskENTER_CRITICAL(&s_post_mux);
    s_post_mask = 0;   /* asked for under the old preset: indexes changed */
    taskEXIT_CRITICAL(&s_post_mux);
    s_cfg = c;
    memset(s_val, 0, sizeof(s_val));
    memset(s_on, 0, sizeof(s_on));
    load_manual(c);
    s_changes++;
    xSemaphoreGive(s_lock);
}

float sig_value(int i) { return i >= 0 && i < CFG_MAX_SIGNALS ? s_val[i] : 0; }
bool sig_on(int i) { return i >= 0 && i < CFG_MAX_SIGNALS && s_on[i]; }
uint32_t sig_changes(void) { return s_changes; }
uint32_t sig_switches(void) { return s_switches; }

const char *sig_set(const char *id, float value)
{
    const char *err = NULL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int k = -1;
    for (int i = 0; s_cfg && i < s_cfg->nsignals; i++) {
        if (!strcmp(s_cfg->signals[i].id, id)) k = i;
    }
    if (k < 0) {
        err = "no such signal";
    } else if (s_cfg->signals[k].src != SRC_MANUAL) {
        err = "this signal comes from a pin, a module or another signal";
    } else {
        if (!s_cfg->signals[k].is_value) value = value != 0;
        if (s_manual[k] != value) {
            s_manual[k] = value;
            s_dirty_us = esp_timer_get_time();
            ESP_LOGI(TAG, "%s = %g", id, value);
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

static const char *const SRC_NAMES[] = {"manual", "pin", "signal", "module"};

cJSON *sig_json(void)
{
    cJSON *a = cJSON_CreateArray();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; s_cfg && i < s_cfg->nsignals; i++) {
        const sig_cfg_t *s = &s_cfg->signals[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", s->id);
        cJSON_AddStringToObject(o, "name", s->name);
        cJSON_AddStringToObject(o, "icon", s->icon);
        cJSON_AddStringToObject(o, "unit", s->unit);
        cJSON_AddStringToObject(o, "kind", s->is_value ? "value" : "bool");
        cJSON_AddStringToObject(o, "src", SRC_NAMES[s->src]);
        cJSON_AddBoolToObject(o, "settable", s->src == SRC_MANUAL);
        cJSON_AddBoolToObject(o, "show", s->show);
        cJSON_AddNumberToObject(o, "decimals", s->decimals);
        double m = pow(10, s->decimals);
        cJSON_AddNumberToObject(o, "value", round(s_val[i] * m) / m);
        cJSON_AddBoolToObject(o, "on", s_on[i]);
        if (inv_sig_is_packet(i)) {   /* the inverter's raw frame, readable */
            char *t = malloc(INV_PKT_TEXT);
            if (t && inv_packet_print(t, INV_PKT_TEXT)) cJSON_AddStringToObject(o, "packet", t);
            free(t);
        }
        cJSON_AddItemToArray(a, o);
    }
    xSemaphoreGive(s_lock);
    return a;
}
