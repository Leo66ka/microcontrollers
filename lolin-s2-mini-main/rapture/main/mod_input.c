/*
 * Inputs: rotary encoder (hardware pulse counter), smart button (click /
 * double / long / toggle), key matrix with number entry and PIN code, touch
 * pins (ESP32-S2 / S3 capacitive sensing).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "driver/gpio.h"
#include "esp_attr.h"
#include "soc/soc_caps.h"
#include "sdkconfig.h"
/* touch sensing of the S2 / S3 (the classic ESP32 has the older touch hardware: not used) */
#define TOUCH_V2 (SOC_TOUCH_SENSOR_SUPPORTED && !CONFIG_IDF_TARGET_ESP32)
#if SOC_PCNT_SUPPORTED
#include "driver/pulse_cnt.h"
#endif
#if TOUCH_V2
#include "driver/touch_pad.h"
#else
typedef int touch_pad_t;
#endif
#include "hw.h"
#include "mod_drv.h"
#include "sig.h"

/* ================================================================== encoder */

typedef struct {
#if SOC_PCNT_SUPPORTED
    pcnt_unit_handle_t u;
    pcnt_channel_handle_t ca, cb;
#else
    volatile int count;   /* C3: quadrature counted in the GPIO interrupt */
    volatile uint8_t ab;
#endif
    int a, b, btn, last, per_detent, sig, target;
    float value, min, max, step;
    bool wrap, pressed, rel;
    int btn_ms, delta_ms;
    float delta;
} enc_t;

static const drv_out_t ENC_OUTS[] = {{"value", 1}, {"delta", 1}, {"pressed", 0}, {NULL, 0}};

static const char *enc_check(const cfg_t *c, const mod_cfg_t *m)
{
    const char *e = drv_check_gpio(m, "a", true, false, false, false);
    if (!e) e = drv_check_gpio(m, "b", true, false, false, false);
    if (!e) e = drv_check_gpio(m, "button", false, false, false, false);
    int t = drv_signal(c, m, "target");
    if (!e && drv_str(m, "target", "")[0] && (t < 0 || c->signals[t].src != SRC_MANUAL || !c->signals[t].is_value))
        e = "target: a manual number signal";
    return e;
}

static int enc_gpios(const mod_cfg_t *m, int *o, int max)
{
    int n = drv_add_gpio(o, 0, max, drv_gpio(m, "a"));
    n = drv_add_gpio(o, n, max, drv_gpio(m, "b"));
    return drv_add_gpio(o, n, max, drv_gpio(m, "button"));
}

#if !SOC_PCNT_SUPPORTED
/* previous AB, current AB -> step (-1, 0, +1); same direction as the PCNT setup */
static const int8_t QDEC[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};

static void IRAM_ATTR enc_isr(void *arg)
{
    enc_t *s = arg;
    uint8_t ab = (uint8_t)((gpio_get_level(s->a) << 1) | gpio_get_level(s->b));
    s->count += QDEC[(s->ab << 2) | ab];
    s->ab = ab;
}
#endif

static void *enc_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    enc_t *s = drv_alloc(sizeof(enc_t));
    if (!s) DRV_ERR("no memory");
    s->a = drv_gpio(m, "a");
    s->b = drv_gpio(m, "b");
    s->btn = drv_gpio(m, "button");
    s->target = drv_signal(c, m, "target");   /* turns this signal (also when the bus or the app changes it) */
    s->min = (float)drv_num(m, "min", 0);
    s->max = (float)drv_num(m, "max", 100);
    s->step = (float)drv_num(m, "step", 1);
    s->wrap = drv_bool(m, "wrap", false);
    s->rel = drv_bool(m, "relative", false);   /* no limits, just counts */
    s->per_detent = (int)fmax(1, drv_num(m, "per_detent", 4));
    s->value = (float)fmin(s->max, fmax(s->min, drv_num(m, "start", s->min)));
#if SOC_PCNT_SUPPORTED
    pcnt_unit_config_t uc = {.high_limit = 30000, .low_limit = -30000};
    if (pcnt_new_unit(&uc, &s->u) != ESP_OK) { free(s); DRV_ERR("no free pulse counter"); }
    pcnt_glitch_filter_config_t fc = {.max_glitch_ns = 1000};
    pcnt_unit_set_glitch_filter(s->u, &fc);
    pcnt_chan_config_t ca = {.edge_gpio_num = s->a, .level_gpio_num = s->b}, cb = {.edge_gpio_num = s->b, .level_gpio_num = s->a};
    pcnt_new_channel(s->u, &ca, &s->ca);
    pcnt_new_channel(s->u, &cb, &s->cb);
    pcnt_channel_set_edge_action(s->ca, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE);
    pcnt_channel_set_level_action(s->ca, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    pcnt_channel_set_edge_action(s->cb, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(s->cb, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    gpio_pullup_en(s->a);
    gpio_pullup_en(s->b);
    pcnt_unit_enable(s->u);
    pcnt_unit_clear_count(s->u);
    pcnt_unit_start(s->u);
#else
    gpio_config_t q = {.pin_bit_mask = (1ULL << s->a) | (1ULL << s->b), .mode = GPIO_MODE_INPUT,
                       .pull_up_en = 1, .intr_type = GPIO_INTR_ANYEDGE};
    gpio_config(&q);
    s->ab = (uint8_t)((gpio_get_level(s->a) << 1) | gpio_get_level(s->b));
    hw_isr_service();
    gpio_isr_handler_add(s->a, enc_isr, s);
    gpio_isr_handler_add(s->b, enc_isr, s);
#endif
    if (s->btn > 0) {
        gpio_config_t io = {.pin_bit_mask = 1ULL << s->btn, .mode = GPIO_MODE_INPUT, .pull_up_en = 1};
        gpio_config(&io);
    }
    return s;
}

static void enc_stop(void *st)
{
    enc_t *s = st;
#if SOC_PCNT_SUPPORTED
    pcnt_unit_stop(s->u);
    pcnt_unit_disable(s->u);
    pcnt_del_channel(s->ca);
    pcnt_del_channel(s->cb);
    pcnt_del_unit(s->u);
#else
    gpio_isr_handler_remove(s->a);
    gpio_isr_handler_remove(s->b);
#endif
    gpio_reset_pin(s->a);
    gpio_reset_pin(s->b);
    if (s->btn > 0) gpio_reset_pin(s->btn);
    free(s);
}

static void enc_tick(void *st, uint32_t dt)
{
    enc_t *s = st;
    int cnt = 0;
#if SOC_PCNT_SUPPORTED
    pcnt_unit_get_count(s->u, &cnt);
#else
    cnt = s->count;
#endif
    int moved = (cnt - s->last) / s->per_detent;
    if (moved) {
        s->last += moved * s->per_detent;
#if SOC_PCNT_SUPPORTED
        if (abs(s->last) > 20000) { pcnt_unit_clear_count(s->u); s->last = 0; }
#endif
        float v = (s->target >= 0 ? sig_value(s->target) : s->value) + moved * s->step;
        if (!s->rel) {
            if (s->wrap) {
                float span = s->max - s->min + s->step;
                while (v > s->max) v -= span;
                while (v < s->min) v += span;
            } else {
                v = fminf(s->max, fmaxf(s->min, v));
            }
        }
        s->value = v;
        if (s->target >= 0) sig_post(s->target, v);
        s->delta = (float)moved;
        s->delta_ms = 0;
    } else if ((s->delta_ms += (int)dt) > 100) {
        s->delta = 0;
    }
    if (s->btn > 0) {
        bool p = gpio_get_level(s->btn) == 0;
        if (p != s->pressed) { if ((s->btn_ms += (int)dt) >= 30) { s->pressed = p; s->btn_ms = 0; } }
        else s->btn_ms = 0;
    }
}

static float enc_out(void *st, int i)
{
    enc_t *s = st;
    return i == 0 ? s->value : i == 1 ? s->delta : s->pressed;
}

static const char *enc_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    enc_t *s = st;
    cJSON *v = cJSON_GetObjectItem(args, "value");
    if (!strcmp(action, "set") && cJSON_IsNumber(v)) { s->value = (float)v->valuedouble; return NULL; }
    return "encoder: set {value}";
}

static void enc_save(void *st, cJSON *o) { cJSON_AddNumberToObject(o, "value", ((enc_t *)st)->value); }
static void enc_restore(void *st, cJSON *o) { enc_t *s = st; s->value = (float)st_num(o, "value", s->value); }

const mod_drv_t DRV_ENCODER = {.type = "encoder", .outs = ENC_OUTS, .check = enc_check, .gpios = enc_gpios, .start = enc_start, .stop = enc_stop, .tick = enc_tick, .out = enc_out, .cmd = enc_cmd, .save = enc_save, .restore = enc_restore};

/* ================================================================== smart button */

typedef struct {
    int sig, g, long_ms, gap_ms, pulse_ms;
    bool raw, pressed, toggle, long_fired;
    int deb_ms, held_ms, since_up_ms, clicks_pending;
    int click_t, double_t, long_t;   /* remaining pulse time */
    uint32_t count;
} sbtn_t;

static const drv_out_t SBTN_OUTS[] = {{"pressed", 0}, {"click", 0}, {"double", 0}, {"long", 0}, {"toggle", 0}, {"clicks", 1}, {NULL, 0}};

static const char *sbtn_check(const cfg_t *c, const mod_cfg_t *m)
{
    if (drv_signal(c, m, "input") < 0 && drv_gpio(m, "pin") < 0) return "choose the button: a signal or a GPIO";
    return drv_check_gpio(m, "pin", false, false, false, false);
}

static int sbtn_gpios(const mod_cfg_t *m, int *o, int max) { return drv_add_gpio(o, 0, max, drv_gpio(m, "pin")); }

static void *sbtn_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    sbtn_t *s = drv_alloc(sizeof(sbtn_t));
    if (!s) DRV_ERR("no memory");
    s->sig = drv_signal(c, m, "input");
    s->g = drv_gpio(m, "pin");
    s->long_ms = (int)fmax(200, drv_num(m, "long_ms", 800));
    s->gap_ms = (int)fmax(100, drv_num(m, "double_ms", 350));
    s->pulse_ms = (int)fmax(20, drv_num(m, "pulse_ms", 200));
    if (s->g > 0) {
        gpio_config_t io = {.pin_bit_mask = 1ULL << s->g, .mode = GPIO_MODE_INPUT, .pull_up_en = 1};
        gpio_config(&io);
    }
    return s;
}

static void sbtn_stop(void *st)
{
    sbtn_t *s = st;
    if (s->g > 0) gpio_reset_pin(s->g);
    free(s);
}

static void sbtn_tick(void *st, uint32_t dt)
{
    sbtn_t *s = st;
    bool in = s->sig >= 0 ? sig_on(s->sig) : gpio_get_level(s->g) == 0;   /* GPIO: button to GND */
    if (s->g > 0 && s->sig < 0) {   /* debounce a raw GPIO */
        if (in != s->raw) { s->raw = in; s->deb_ms = 0; in = s->pressed; }
        else if ((s->deb_ms += (int)dt) < 25) in = s->pressed;
    }
    int d = (int)dt;
    s->click_t = s->click_t > d ? s->click_t - d : 0;
    s->double_t = s->double_t > d ? s->double_t - d : 0;
    s->long_t = s->long_t > d ? s->long_t - d : 0;
    if (in && !s->pressed) { s->held_ms = 0; s->long_fired = false; }
    if (in) {
        s->held_ms += d;
        if (!s->long_fired && s->held_ms >= s->long_ms) { s->long_fired = true; s->long_t = s->pulse_ms; s->clicks_pending = 0; }
    }
    if (!in && s->pressed && !s->long_fired) { s->clicks_pending++; s->since_up_ms = 0; }
    s->pressed = in;
    if (!in && s->clicks_pending) {
        s->since_up_ms += d;
        if (s->clicks_pending >= 2) {
            s->double_t = s->pulse_ms;
            s->clicks_pending = 0;
            s->count += 2;
        } else if (s->since_up_ms >= s->gap_ms) {
            s->click_t = s->pulse_ms;
            s->toggle = !s->toggle;
            s->clicks_pending = 0;
            s->count++;
        }
    }
}

static float sbtn_out(void *st, int i)
{
    sbtn_t *s = st;
    switch (i) {
    case 0: return s->pressed;
    case 1: return s->click_t > 0;
    case 2: return s->double_t > 0;
    case 3: return s->long_t > 0;
    case 4: return s->toggle;
    default: return (float)s->count;
    }
}

static const char *sbtn_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    sbtn_t *s = st;
    if (!strcmp(action, "toggle")) { s->toggle = !s->toggle; return NULL; }
    if (!strcmp(action, "click")) { s->click_t = s->pulse_ms; s->toggle = !s->toggle; return NULL; }
    return "smart_button: click / toggle";
}

static void sbtn_save(void *st, cJSON *o) { sbtn_t *s = st; cJSON_AddBoolToObject(o, "toggle", s->toggle); cJSON_AddNumberToObject(o, "_clicks", s->count); }
static void sbtn_restore(void *st, cJSON *o) { sbtn_t *s = st; s->toggle = st_bool(o, "toggle", false); s->count = (uint32_t)st_num(o, "_clicks", 0); }

const mod_drv_t DRV_SMART_BUTTON = {.type = "smart_button", .outs = SBTN_OUTS, .check = sbtn_check, .gpios = sbtn_gpios, .start = sbtn_start, .stop = sbtn_stop, .tick = sbtn_tick, .out = sbtn_out, .cmd = sbtn_cmd, .save = sbtn_save, .restore = sbtn_restore};

/* ================================================================== key matrix */

typedef struct {
    int rows[4], cols[4], nr, nc;
    char map[17];
    char code[17];
    char entry[17];
    char key, last_key;
    int deb_ms, ok_t, bad_t;
    float number;
    uint32_t presses;
} kp_t;

static const drv_out_t KP_OUTS[] = {{"key", 1}, {"pressed", 0}, {"number", 1}, {"code_ok", 0}, {"code_bad", 0}, {"presses", 1}, {NULL, 0}};

static const char *kp_check(const cfg_t *c, const mod_cfg_t *m)
{
    int r[8], k[8];
    int nr = drv_gpios(m, "rows", r, 8), nc = drv_gpios(m, "cols", k, 8);
    if (nr < 1 || nr > 4 || nc < 1 || nc > 4) return "rows and cols: 1..4 GPIOs each";
    return NULL;
}

static int kp_gpios(const mod_cfg_t *m, int *o, int max)
{
    int r[4], k[4], n = 0;
    int nr = drv_gpios(m, "rows", r, 4), nc = drv_gpios(m, "cols", k, 4);
    for (int i = 0; i < nr; i++) n = drv_add_gpio(o, n, max, r[i]);
    for (int i = 0; i < nc; i++) n = drv_add_gpio(o, n, max, k[i]);
    return n;
}

static void *kp_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    kp_t *s = drv_alloc(sizeof(kp_t));
    if (!s) DRV_ERR("no memory");
    s->nr = drv_gpios(m, "rows", s->rows, 4);
    s->nc = drv_gpios(m, "cols", s->cols, 4);
    snprintf(s->map, sizeof(s->map), "%s", drv_str(m, "keys", "123A456B789C*0#D"));
    snprintf(s->code, sizeof(s->code), "%s", drv_str(m, "code", ""));
    for (int i = 0; i < s->nr; i++) {
        gpio_config_t io = {.pin_bit_mask = 1ULL << s->rows[i], .mode = GPIO_MODE_OUTPUT_OD};
        gpio_config(&io);
        gpio_set_level(s->rows[i], 1);
    }
    for (int i = 0; i < s->nc; i++) {
        gpio_config_t io = {.pin_bit_mask = 1ULL << s->cols[i], .mode = GPIO_MODE_INPUT, .pull_up_en = 1};
        gpio_config(&io);
    }
    return s;
}

static void kp_stop(void *st)
{
    kp_t *s = st;
    for (int i = 0; i < s->nr; i++) gpio_reset_pin(s->rows[i]);
    for (int i = 0; i < s->nc; i++) gpio_reset_pin(s->cols[i]);
    free(s);
}

static void kp_key(kp_t *s, char k)
{
    s->presses++;
    size_t n = strlen(s->entry);
    if (k == '*') { s->entry[0] = 0; return; }
    if (k == '#') {
        if (s->code[0]) {
            if (!strcmp(s->entry, s->code)) s->ok_t = 1500;
            else s->bad_t = 1500;
        }
        if (n) s->number = (float)atof(s->entry);
        s->entry[0] = 0;
        return;
    }
    if (n < sizeof(s->entry) - 1) { s->entry[n] = k; s->entry[n + 1] = 0; }
}

static void kp_tick(void *st, uint32_t dt)
{
    kp_t *s = st;
    char k = 0;
    for (int r = 0; r < s->nr && !k; r++) {
        gpio_set_level(s->rows[r], 0);
        for (volatile int w = 0; w < 50; w++) {}
        for (int c = 0; c < s->nc; c++) {
            if (gpio_get_level(s->cols[c]) == 0) { int i = r * s->nc + c; k = i < (int)strlen(s->map) ? s->map[i] : '?'; break; }
        }
        gpio_set_level(s->rows[r], 1);
    }
    s->ok_t = s->ok_t > (int)dt ? s->ok_t - (int)dt : 0;
    s->bad_t = s->bad_t > (int)dt ? s->bad_t - (int)dt : 0;
    if (k != s->last_key) { s->last_key = k; s->deb_ms = 0; return; }
    if ((s->deb_ms += (int)dt) < 30 || k == s->key) return;
    s->key = k;
    if (k) kp_key(s, k);
}

static float kp_out(void *st, int i)
{
    kp_t *s = st;
    switch (i) {
    case 0: return s->key >= '0' && s->key <= '9' ? s->key - '0' : (float)s->key;
    case 1: return s->key != 0;
    case 2: return s->number;
    case 3: return s->ok_t > 0;
    case 4: return s->bad_t > 0;
    default: return (float)s->presses;
    }
}

static void kp_info(void *st, cJSON *o)
{
    kp_t *s = st;
    char k[2] = {s->key, 0};
    cJSON_AddStringToObject(o, "key", k);
    cJSON_AddNumberToObject(o, "typed", (double)strlen(s->entry));   /* digits only as a count: it may be a PIN */
}

static void kp_save(void *st, cJSON *o) { cJSON_AddNumberToObject(o, "number", ((kp_t *)st)->number); }
static void kp_restore(void *st, cJSON *o) { kp_t *s = st; s->number = (float)st_num(o, "number", 0); }

const mod_drv_t DRV_KEYPAD = {.type = "keypad", .outs = KP_OUTS, .check = kp_check, .gpios = kp_gpios, .start = kp_start, .stop = kp_stop, .tick = kp_tick, .out = kp_out, .info = kp_info, .save = kp_save, .restore = kp_restore};

/* ================================================================== touch pins (S2 / S3) */

typedef struct {
    int g;
    touch_pad_t pad;
    uint32_t base, val;
    float thr;
    int cal_ms, n;
    bool touched, toggle, last;
    uint64_t sum;
} touch_t;

static const drv_out_t TOUCH_OUTS[] = {{"touched", 0}, {"toggle", 0}, {"value", 1}, {NULL, 0}};

static const char *touch_check(const cfg_t *c, const mod_cfg_t *m)
{
#if !TOUCH_V2
    return "touch: ESP32-S2 / S3 only";
#endif
    int g = drv_gpio(m, "pin");
    if (g < 1 || g > 14) return "touch pins: GPIO1-14";
    return drv_check_gpio(m, "pin", true, false, false, false);
}

static void *touch_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    static bool inited;
    touch_t *s = drv_alloc(sizeof(touch_t));
    if (!s) DRV_ERR("no memory");
    s->g = drv_gpio(m, "pin");
    s->pad = (touch_pad_t)s->g;   /* S2 / S3: TOUCH n = GPIO n */
    s->thr = (float)fmax(1, drv_num(m, "threshold", 3)) / 100.0f;
#if TOUCH_V2
    if (!inited) {
        touch_pad_init();
        touch_pad_set_fsm_mode(TOUCH_FSM_MODE_TIMER);
        inited = true;
    }
    touch_pad_config(s->pad);
    touch_pad_fsm_start();
#else
    (void)inited;
#endif
    return s;
}

static void touch_stop(void *st) { free(st); }

static void touch_tick(void *st, uint32_t dt)
{
    touch_t *s = st;
    uint32_t v = 0;
#if TOUCH_V2
    if (touch_pad_read_raw_data(s->pad, &v) != ESP_OK || !v) return;
#else
    return;
#endif
    s->val = v;
    if (s->cal_ms < 1000) {   /* first second: untouched level */
        s->cal_ms += (int)dt;
        s->sum += v;
        s->n++;
        s->base = (uint32_t)(s->sum / (uint64_t)s->n);
        return;
    }
    float rel = ((float)v - (float)s->base) / (float)s->base;
    bool t = s->touched ? rel > s->thr * 0.6f : rel > s->thr;
    if (!t) s->base = (s->base * 63 + v) / 64;   /* follow slow drift */
    if (t && !s->last) s->toggle = !s->toggle;
    s->last = t;
    s->touched = t;
}

static float touch_out(void *st, int i)
{
    touch_t *s = st;
    if (i == 0) return s->touched;
    if (i == 1) return s->toggle;
    return s->base ? roundf(((float)s->val - (float)s->base) * 1000.0f / (float)s->base) / 10.0f : 0;   /* % above idle */
}

static void touch_save(void *st, cJSON *o) { cJSON_AddBoolToObject(o, "toggle", ((touch_t *)st)->toggle); }
static void touch_restore(void *st, cJSON *o) { touch_t *s = st; s->toggle = st_bool(o, "toggle", false); s->last = true; }

const mod_drv_t DRV_TOUCH = {.type = "touch", .outs = TOUCH_OUTS, .check = touch_check, .gpios = sbtn_gpios, .start = touch_start, .stop = touch_stop, .tick = touch_tick, .out = touch_out, .save = touch_save, .restore = touch_restore};
