/*
 * Actuators: servo (50 Hz pulses), buzzer (tones, beeps, sirens, melodies),
 * stepper motor through a STEP/DIR driver (A4988, DRV8825, TMC2208...) with
 * acceleration.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "io.h"
#include "mod_drv.h"
#include "sig.h"

/* ================================================================== servo */

typedef struct {
    int ch, sig;
    float range, min_us, max_us, speed, angle, target;
    bool invert, percent;
} servo_t;

static const drv_out_t SERVO_OUTS[] = {{"angle", 1}, {"target", 1}, {"moving", 0}, {NULL, 0}};

static const char *servo_check(const cfg_t *c, const mod_cfg_t *m) { return drv_check_gpio(m, "pin", true, true, false, false); }
static int pin_gpios(const mod_cfg_t *m, int *o, int max) { return drv_add_gpio(o, 0, max, drv_gpio(m, "pin")); }

static void servo_write(servo_t *s)
{
    float a = s->invert ? s->range - s->angle : s->angle;
    float us = s->min_us + (s->max_us - s->min_us) * a / s->range;
    io_ledc_write(s->ch, (uint32_t)(us / 20000.0f * 16383));
}

static void *servo_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    servo_t *s = drv_alloc(sizeof(servo_t));
    if (!s) DRV_ERR("no memory");
    s->ch = io_ledc_alloc(drv_gpio(m, "pin"), 50, 14, false);
    if (s->ch < 0) { free(s); DRV_ERR("no free PWM channel / timer"); }
    s->range = (float)fmax(10, drv_num(m, "range", 180));
    s->min_us = (float)drv_num(m, "min_us", 500);
    s->max_us = (float)drv_num(m, "max_us", 2500);
    s->speed = (float)fmax(0, drv_num(m, "speed", 0));   /* degrees per second, 0 = at once */
    s->invert = drv_bool(m, "invert", false);
    s->percent = drv_bool(m, "percent", false);   /* input 0..100 % instead of degrees */
    s->sig = drv_signal(c, m, "input");
    s->angle = s->target = (float)fmin(s->range, fmax(0, drv_num(m, "start", s->range / 2)));
    servo_write(s);
    return s;
}

static void servo_stop(void *st)
{
    servo_t *s = st;
    io_ledc_free(s->ch);
    free(s);
}

static void servo_tick(void *st, uint32_t dt)
{
    servo_t *s = st;
    if (s->sig >= 0) {
        float v = sig_value(s->sig);
        s->target = s->percent ? v / 100.0f * s->range : v;
    }
    s->target = fminf(s->range, fmaxf(0, s->target));
    float a = s->angle;
    if (s->speed <= 0) a = s->target;
    else {
        float step = s->speed * dt / 1000.0f;
        a = fabsf(s->target - a) <= step ? s->target : a + (s->target > a ? step : -step);
    }
    if (a != s->angle) {
        s->angle = a;
        servo_write(s);
    }
}

static float servo_out(void *st, int i)
{
    servo_t *s = st;
    return i == 0 ? roundf(s->angle) : i == 1 ? s->target : s->angle != s->target;
}

static const char *servo_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    servo_t *s = st;
    if (strcmp(action, "set")) return "servo: set {angle}";
    if (s->sig >= 0) return "the angle comes from a signal";
    cJSON *a = cJSON_GetObjectItem(args, "angle");
    if (!cJSON_IsNumber(a)) return "angle required";
    s->target = (float)a->valuedouble;
    return NULL;
}

static void servo_save(void *st, cJSON *o) { servo_t *s = st; if (s->sig < 0) cJSON_AddNumberToObject(o, "target", s->target); }
static void servo_restore(void *st, cJSON *o)
{
    servo_t *s = st;
    if (s->sig >= 0 || !cJSON_GetObjectItem(o, "target")) return;
    s->target = s->angle = (float)st_num(o, "target", s->target);   /* back where it was, no sweep */
    servo_write(s);
}

const mod_drv_t DRV_SERVO = {.type = "servo", .outs = SERVO_OUTS, .check = servo_check, .gpios = pin_gpios, .start = servo_start, .stop = servo_stop, .tick = servo_tick, .out = servo_out, .cmd = servo_cmd, .save = servo_save, .restore = servo_restore};

/* ================================================================== buzzer */

#define MEL_MAX 96
typedef struct { uint16_t hz, ms; } note_t;

typedef struct {
    int ch, sig, pattern, freq, ms;
    uint32_t duty;
    bool active, last_in, playing;
    note_t mel[MEL_MAX];
    int nmel, pos;
    bool mel_on, loop;
    note_t tune[MEL_MAX];   /* the melody from the preset (pattern "melody") */
    int ntune;
} buz_t;

enum { BZ_BEEP, BZ_CONT, BZ_ALARM, BZ_ONCE, BZ_MELODY };
static const drv_out_t BUZ_OUTS[] = {{"playing", 0}, {NULL, 0}};

/* "C5:200 E5:200 G5:400 R:100 A#4:300" -> notes */
static int parse_melody(const char *txt, note_t *out, int max)
{
    static const int semis[7] = {9, 11, 0, 2, 4, 5, 7};   /* A B C D E F G from C */
    int n = 0;
    const char *p = txt;
    while (p && *p && n < max) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        char c = (char)toupper((unsigned char)*p++);
        float hz = 0;
        if (c >= 'A' && c <= 'G') {
            int semi = semis[c - 'A'];
            if (*p == '#') { semi++; p++; } else if (*p == 'b') { semi--; p++; }
            int oct = isdigit((unsigned char)*p) ? *p++ - '0' : 4;
            int midi = 12 * (oct + 1) + semi;
            hz = 440.0f * powf(2.0f, (midi - 69) / 12.0f);
        } else if (c != 'R') {
            while (*p && *p != ' ' && *p != ',') p++;
            continue;
        }
        int ms = 200;
        if (*p == ':') ms = atoi(++p);
        while (*p && *p != ' ' && *p != ',') p++;
        out[n].hz = (uint16_t)hz;
        out[n].ms = (uint16_t)(ms > 0 && ms < 10000 ? ms : 200);
        n++;
    }
    return n;
}

static void buz_tone(buz_t *s, int hz)
{
    if (hz <= 0) { io_ledc_write(s->ch, 0); return; }
    if (!s->active) io_ledc_freq(s->ch, (uint32_t)hz);
    io_ledc_write(s->ch, s->active ? 1023 : s->duty);
}

static void *buz_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    buz_t *s = drv_alloc(sizeof(buz_t));
    if (!s) DRV_ERR("no memory");
    s->active = drv_bool(m, "active", false);   /* active buzzer: has its own generator */
    s->freq = (int)fmin(10000, fmax(50, drv_num(m, "freq", 2700)));
    s->ch = io_ledc_alloc(drv_gpio(m, "pin"), s->active ? 1000 : (uint32_t)s->freq, 10, !s->active);
    if (s->ch < 0) { free(s); DRV_ERR("no free PWM channel / timer"); }
    s->duty = (uint32_t)(fmin(100, fmax(1, drv_num(m, "volume", 50))) / 100.0 * 512);   /* 50 % duty = loudest */
    const char *pt = drv_str(m, "pattern", "beep");
    s->pattern = !strcmp(pt, "continuous") ? BZ_CONT : !strcmp(pt, "alarm") ? BZ_ALARM : !strcmp(pt, "once") ? BZ_ONCE
               : !strcmp(pt, "melody") ? BZ_MELODY : BZ_BEEP;
    s->ntune = parse_melody(drv_str(m, "melody", "C5:150 E5:150 G5:300"), s->tune, MEL_MAX);
    s->sig = drv_signal(c, m, "input");
    buz_tone(s, 0);
    return s;
}

static void buz_stop(void *st)
{
    buz_t *s = st;
    io_ledc_free(s->ch);
    free(s);
}

static void play(buz_t *s, const note_t *notes, int n, bool loop)
{
    if (notes != s->mel) memcpy(s->mel, notes, sizeof(note_t) * (size_t)n);
    s->nmel = n;
    s->pos = 0;
    s->ms = 0;
    s->loop = loop;
    s->mel_on = n > 0;
    if (n) buz_tone(s, s->mel[0].hz);
}

static void buz_tick(void *st, uint32_t dt)
{
    buz_t *s = st;
    bool in = s->sig >= 0 && sig_on(s->sig);
    if (s->sig >= 0 && in != s->last_in) {
        s->last_in = in;
        if (in) {
            note_t pat[2];
            switch (s->pattern) {
            case BZ_CONT: pat[0] = (note_t){(uint16_t)s->freq, 60000}; play(s, pat, 1, true); break;
            case BZ_ALARM: pat[0] = (note_t){(uint16_t)s->freq, 300}; pat[1] = (note_t){(uint16_t)(s->freq * 3 / 4), 300}; play(s, pat, 2, true); break;
            case BZ_ONCE: pat[0] = (note_t){(uint16_t)s->freq, 150}; play(s, pat, 1, false); break;
            case BZ_MELODY: play(s, s->tune, s->ntune, false); break;
            default: pat[0] = (note_t){(uint16_t)s->freq, 200}; pat[1] = (note_t){0, 200}; play(s, pat, 2, true); break;
            }
        } else if (s->pattern != BZ_ONCE && s->pattern != BZ_MELODY) {
            s->mel_on = false;
            buz_tone(s, 0);
        }
    }
    if (!s->mel_on) { s->playing = false; return; }
    s->playing = true;
    s->ms += (int)dt;
    if (s->ms < s->mel[s->pos].ms) return;
    s->ms = 0;
    if (++s->pos >= s->nmel) {
        if (!s->loop) { s->mel_on = false; buz_tone(s, 0); return; }
        s->pos = 0;
    }
    buz_tone(s, s->mel[s->pos].hz);
}

static float buz_out(void *st, int i) { return ((buz_t *)st)->playing; }

static const char *buz_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    buz_t *s = st;
    if (!strcmp(action, "stop")) { s->mel_on = false; buz_tone(s, 0); return NULL; }
    if (!strcmp(action, "beep")) {
        cJSON *f = cJSON_GetObjectItem(args, "freq"), *ms = cJSON_GetObjectItem(args, "ms");
        note_t n = {(uint16_t)(cJSON_IsNumber(f) ? f->valuedouble : s->freq), (uint16_t)(cJSON_IsNumber(ms) ? ms->valuedouble : 200)};
        play(s, &n, 1, false);
        return NULL;
    }
    if (!strcmp(action, "melody")) {
        cJSON *t = cJSON_GetObjectItem(args, "notes");
        note_t tmp[MEL_MAX];
        int n = parse_melody(cJSON_IsString(t) ? t->valuestring : "", tmp, MEL_MAX);
        if (!n) return "notes like \"C5:200 E5:200 G5:400 R:100\"";
        play(s, tmp, n, false);
        return NULL;
    }
    if (!strcmp(action, "play")) { play(s, s->tune, s->ntune, false); return NULL; }
    return "buzzer: beep {freq, ms} / melody {notes} / play / stop";
}

const mod_drv_t DRV_BUZZER = {.type = "buzzer", .outs = BUZ_OUTS, .check = servo_check, .gpios = pin_gpios, .start = buz_start, .stop = buz_stop, .tick = buz_tick, .out = buz_out, .cmd = buz_cmd};

/* ================================================================== stepper (STEP / DIR) */

typedef struct {
    int step, dir, en, sig;
    gptimer_handle_t tm;
    volatile int32_t pos, target;
    volatile int dirv;          /* +1 / -1 */
    volatile bool level, run, pos_mode;
    float speed, max_speed, accel, scale, want_speed;
    bool invert, en_low, input_speed, hold;
    uint32_t idle_ms;
} stp_t;

static const drv_out_t STP_OUTS[] = {{"pos", 1}, {"target", 1}, {"speed", 1}, {"moving", 0}, {NULL, 0}};

static const char *stp_check(const cfg_t *c, const mod_cfg_t *m)
{
    const char *e = drv_check_gpio(m, "step", true, true, false, false);
    if (!e) e = drv_check_gpio(m, "dir", true, true, false, false);
    if (!e) e = drv_check_gpio(m, "enable", false, true, false, false);
    return e;
}

static int stp_gpios(const mod_cfg_t *m, int *o, int max)
{
    int n = drv_add_gpio(o, 0, max, drv_gpio(m, "step"));
    n = drv_add_gpio(o, n, max, drv_gpio(m, "dir"));
    return drv_add_gpio(o, n, max, drv_gpio(m, "enable"));
}

static bool stp_isr(gptimer_handle_t t, const gptimer_alarm_event_data_t *e, void *arg)
{
    stp_t *s = arg;
    if (s->level) {
        gpio_set_level(s->step, 0);
        s->level = false;
        s->pos += s->dirv;
    } else if (s->run && !(s->pos_mode && s->pos == s->target)) {
        gpio_set_level(s->step, 1);
        s->level = true;
    }
    return false;
}

static void stp_period(stp_t *s, float sps)
{
    uint64_t half = (uint64_t)(500000.0f / fmaxf(sps, 5));
    gptimer_alarm_config_t ac = {.alarm_count = half < 20 ? 20 : half, .reload_count = 0, .flags.auto_reload_on_alarm = true};
    gptimer_set_alarm_action(s->tm, &ac);
}

static void *stp_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    stp_t *s = drv_alloc(sizeof(stp_t));
    if (!s) DRV_ERR("no memory");
    s->step = drv_gpio(m, "step");
    s->dir = drv_gpio(m, "dir");
    s->en = drv_gpio(m, "enable");
    s->max_speed = (float)fmax(1, drv_num(m, "max_speed", 800));
    s->accel = (float)fmax(1, drv_num(m, "accel", 1000));
    s->invert = drv_bool(m, "invert", false);
    s->hold = drv_bool(m, "hold", false);   /* keep the driver enabled when idle */
    const char *unit = drv_str(m, "unit", "steps");
    float spr = (float)fmax(1, drv_num(m, "steps_per_rev", 200));
    s->scale = !strcmp(unit, "deg") ? spr / 360.0f : !strcmp(unit, "rev") ? spr : 1;   /* steps per input unit */
    s->input_speed = !strcmp(drv_str(m, "mode", "position"), "speed");
    s->pos_mode = !s->input_speed;
    s->sig = drv_signal(c, m, "input");
    gpio_config_t io = {.pin_bit_mask = (1ULL << s->step) | (1ULL << s->dir) | (s->en > 0 ? 1ULL << s->en : 0), .mode = GPIO_MODE_OUTPUT};
    gpio_config(&io);
    gpio_set_level(s->step, 0);
    if (s->en > 0) gpio_set_level(s->en, 1);   /* EN is active low on most drivers: off */
    s->dirv = 1;
    gptimer_config_t tc = {.clk_src = GPTIMER_CLK_SRC_DEFAULT, .direction = GPTIMER_COUNT_UP, .resolution_hz = 1000000};
    if (gptimer_new_timer(&tc, &s->tm) != ESP_OK) { free(s); DRV_ERR("no free hardware timer"); }
    gptimer_event_callbacks_t cb = {.on_alarm = stp_isr};
    gptimer_register_event_callbacks(s->tm, &cb, s);
    gptimer_enable(s->tm);
    stp_period(s, 100);
    gptimer_start(s->tm);
    return s;
}

static void stp_stop(void *st)
{
    stp_t *s = st;
    gptimer_stop(s->tm);
    gptimer_disable(s->tm);
    gptimer_del_timer(s->tm);
    if (s->en > 0) gpio_set_level(s->en, 1);
    gpio_reset_pin(s->step);
    gpio_reset_pin(s->dir);
    if (s->en > 0) gpio_reset_pin(s->en);
    free(s);
}

static void stp_tick(void *st, uint32_t dt)
{
    stp_t *s = st;
    float d = dt / 1000.0f;
    if (s->sig >= 0) {
        float v = sig_value(s->sig);
        if (s->input_speed) s->want_speed = v * s->scale;
        else s->target = (int32_t)lroundf(v * s->scale);
    }
    /* signed speed we want now */
    float want;
    if (s->pos_mode) {
        int32_t togo = s->target - s->pos;
        float vmax = sqrtf(2 * s->accel * fabsf((float)togo));   /* still able to stop in time */
        want = togo == 0 ? 0 : (togo > 0 ? 1 : -1) * fminf(s->max_speed, vmax);
    } else {
        want = fmaxf(-s->max_speed, fminf(s->max_speed, s->want_speed));
    }
    float v = s->dirv * s->speed;   /* current signed speed */
    float dv = s->accel * d;
    v = fabsf(want - v) <= dv ? want : v + (want > v ? dv : -dv);
    if (fabsf(v) < 5 && ((s->pos_mode && s->pos == s->target) || want == 0)) v = 0;
    int nd = v > 0 ? 1 : v < 0 ? -1 : s->dirv;
    if (nd != s->dirv && !s->level) {
        s->dirv = nd;
        gpio_set_level(s->dir, (nd > 0) ^ s->invert);
    }
    s->speed = fabsf(v);
    s->run = s->speed >= 5;
    if (s->run) stp_period(s, s->speed);
    if (s->en > 0) {
        s->idle_ms = s->run ? 0 : s->idle_ms + dt;
        gpio_set_level(s->en, s->run || s->hold || s->idle_ms < 500 ? 0 : 1);
    }
}

static float stp_out(void *st, int i)
{
    stp_t *s = st;
    switch (i) {
    case 0: return s->pos / s->scale;
    case 1: return s->target / s->scale;
    case 2: return s->dirv * s->speed;
    default: return s->run;
    }
}

static const char *stp_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    stp_t *s = st;
    cJSON *v = cJSON_GetObjectItem(args, "value");
    double x = cJSON_IsNumber(v) ? v->valuedouble : 0;
    if (!strcmp(action, "zero")) { s->pos = s->target = 0; return NULL; }
    if (!strcmp(action, "stop")) { s->pos_mode = true; s->target = s->pos; s->want_speed = 0; return NULL; }
    if (s->sig >= 0 && strcmp(action, "zero")) return "the motor follows a signal";
    if (!strcmp(action, "goto")) { s->pos_mode = true; s->target = (int32_t)lround(x * s->scale); return NULL; }
    if (!strcmp(action, "move")) { s->pos_mode = true; s->target = s->pos + (int32_t)lround(x * s->scale); return NULL; }
    if (!strcmp(action, "speed")) { s->pos_mode = false; s->want_speed = (float)(x * s->scale); return NULL; }
    return "stepper: goto / move / speed {value}, stop, zero";
}

static void stp_save(void *st, cJSON *o)
{
    stp_t *s = st;
    cJSON_AddNumberToObject(o, "_pos", s->pos);
    if (s->sig < 0) cJSON_AddNumberToObject(o, "target", s->target);
}
static void stp_restore(void *st, cJSON *o)
{
    stp_t *s = st;
    s->pos = (int32_t)st_num(o, "_pos", 0);   /* the motor did not move while off */
    s->target = s->sig >= 0 ? s->pos : (int32_t)st_num(o, "target", s->pos);
}

const mod_drv_t DRV_STEPPER = {.type = "stepper", .outs = STP_OUTS, .check = stp_check, .gpios = stp_gpios, .start = stp_start, .stop = stp_stop, .tick = stp_tick, .out = stp_out, .cmd = stp_cmd, .save = stp_save, .restore = stp_restore};
