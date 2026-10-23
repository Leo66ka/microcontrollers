/*
 * Smart functions on signals: math, pulse counter with rate, PID regulator,
 * thermostat (heat / cool with hysteresis and compressor protection).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "mod_drv.h"
#include "sig.h"

static int sig_list(const cfg_t *c, const mod_cfg_t *m, const char *k, int *out, int max)
{
    cJSON *a = cJSON_GetObjectItem(m->p, k), *it;
    int n = 0;
    cJSON_ArrayForEach(it, a) {
        if (n >= max || !cJSON_IsString(it)) continue;
        int idx = -1;
        for (int i = 0; i < c->nsignals; i++) if (!strcmp(c->signals[i].id, it->valuestring)) idx = i;
        out[n++] = idx;
    }
    return n;
}

static void free_st(void *st) { free(st); }

/* ================================================================== math */

enum { M_ADD, M_SUB, M_MUL, M_DIV, M_MIN, M_MAX, M_AVG, M_ABS, M_MAP, M_CLAMP, M_ROUND, M_DIFF, M_SMOOTH, M_COUNT };
static const char *const M_OPS[M_COUNT] = {"add", "sub", "mul", "div", "min", "max", "avg", "abs", "map", "clamp", "round", "diff", "smooth"};

typedef struct {
    int op, in[8], n;
    float k, in_min, in_max, out_min, out_max, out, last, alpha;
    bool first;
} math_t;

static const drv_out_t MATH_OUTS[] = {{"out", 1}, {NULL, 0}};

static int math_op(const char *s)
{
    for (int i = 0; s && i < M_COUNT; i++) if (!strcmp(s, M_OPS[i])) return i;
    return -1;
}

static const char *math_check(const cfg_t *c, const mod_cfg_t *m)
{
    if (math_op(drv_str(m, "op", "add")) < 0) return "op: add sub mul div min max avg abs map clamp round diff smooth";
    int in[8];
    if (sig_list(c, m, "inputs", in, 8) < 1) return "choose at least one input signal";
    return NULL;
}

static void *math_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    math_t *s = drv_alloc(sizeof(math_t));
    if (!s) DRV_ERR("no memory");
    s->op = math_op(drv_str(m, "op", "add"));
    s->n = sig_list(c, m, "inputs", s->in, 8);
    s->k = (float)drv_num(m, "k", 0);
    s->in_min = (float)drv_num(m, "in_min", 0);
    s->in_max = (float)drv_num(m, "in_max", 100);
    s->out_min = (float)drv_num(m, "out_min", 0);
    s->out_max = (float)drv_num(m, "out_max", 100);
    s->alpha = (float)fmin(1, fmax(0.001, drv_num(m, "smooth", 0.1)));
    s->first = true;
    return s;
}

static void math_tick(void *st, uint32_t dt)
{
    math_t *s = st;
    float v[8];
    for (int i = 0; i < s->n; i++) v[i] = s->in[i] >= 0 ? sig_value(s->in[i]) : 0;
    float r = v[0];
    switch (s->op) {
    case M_ADD: r = s->k; for (int i = 0; i < s->n; i++) r += v[i]; break;
    case M_SUB: r = v[0]; for (int i = 1; i < s->n; i++) r -= v[i]; if (s->n == 1) r -= s->k; break;
    case M_MUL: r = s->n > 1 ? v[0] * v[1] : v[0] * (s->k ? s->k : 1); break;
    case M_DIV: { float d = s->n > 1 ? v[1] : s->k; r = d ? v[0] / d : 0; break; }
    case M_MIN: for (int i = 1; i < s->n; i++) r = fminf(r, v[i]); break;
    case M_MAX: for (int i = 1; i < s->n; i++) r = fmaxf(r, v[i]); break;
    case M_AVG: r = 0; for (int i = 0; i < s->n; i++) r += v[i]; r /= (float)s->n; break;
    case M_ABS: r = fabsf(v[0]); break;
    case M_MAP: {
        float span = s->in_max - s->in_min;
        r = span ? s->out_min + (v[0] - s->in_min) * (s->out_max - s->out_min) / span : s->out_min;
        break;
    }
    case M_CLAMP: r = fminf(s->out_max, fmaxf(s->out_min, v[0])); break;
    case M_ROUND: { float q = s->k ? s->k : 1; r = roundf(v[0] / q) * q; break; }
    case M_DIFF: r = s->first ? 0 : (v[0] - s->last) * 1000.0f / (float)(dt ? dt : 10); s->last = v[0]; break;   /* per second */
    case M_SMOOTH: r = s->first ? v[0] : s->out + (v[0] - s->out) * s->alpha; break;
    }
    if (s->op == M_DIFF) s->out = s->first ? 0 : s->out * 0.9f + r * 0.1f;
    else s->out = r;
    s->first = false;
}

static float math_out(void *st, int i) { return ((math_t *)st)->out; }

const mod_drv_t DRV_MATH = {.type = "math", .outs = MATH_OUTS, .check = math_check, .start = math_start, .stop = free_st, .tick = math_tick, .out = math_out};

/* ================================================================== counter */

typedef struct {
    int in, rst;
    bool last, last_rst, both;
    uint32_t count, sec_ms;
    uint16_t per_s[60];
    int slot;
    float rate;
    double total;
    float per_pulse;
} cnt_t;

static const drv_out_t CNT_OUTS[] = {{"count", 1}, {"per_min", 1}, {"total", 1}, {NULL, 0}};

static const char *cnt_check(const cfg_t *c, const mod_cfg_t *m) { return drv_signal(c, m, "input") < 0 ? "choose the input signal" : NULL; }

static void *cnt_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    cnt_t *s = drv_alloc(sizeof(cnt_t));
    if (!s) DRV_ERR("no memory");
    s->in = drv_signal(c, m, "input");
    s->rst = drv_signal(c, m, "reset");
    s->both = drv_bool(m, "both_edges", false);
    s->per_pulse = (float)drv_num(m, "per_pulse", 1);   /* e.g. 0.001 m3 per pulse of a water meter */
    return s;
}

static void cnt_tick(void *st, uint32_t dt)
{
    cnt_t *s = st;
    bool v = sig_on(s->in);
    if (v != s->last && (v || s->both)) { s->count++; s->per_s[s->slot]++; s->total += s->per_pulse; }
    s->last = v;
    if (s->rst >= 0) {
        bool r = sig_on(s->rst);
        if (r && !s->last_rst) s->count = 0;
        s->last_rst = r;
    }
    if ((s->sec_ms += dt) >= 1000) {
        s->sec_ms = 0;
        uint32_t sum = 0;
        for (int i = 0; i < 60; i++) sum += s->per_s[i];
        s->rate = (float)sum;
        s->slot = (s->slot + 1) % 60;
        s->per_s[s->slot] = 0;
    }
}

static float cnt_out(void *st, int i)
{
    cnt_t *s = st;
    return i == 0 ? (float)s->count : i == 1 ? s->rate : (float)s->total;
}

static const char *cnt_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    cnt_t *s = st;
    if (!strcmp(action, "reset")) { s->count = 0; s->total = 0; return NULL; }
    return "counter: reset";
}

static void cnt_save(void *st, cJSON *o) { cnt_t *s = st; cJSON_AddNumberToObject(o, "_count", s->count); cJSON_AddNumberToObject(o, "_total", s->total); }
static void cnt_restore(void *st, cJSON *o) { cnt_t *s = st; s->count = (uint32_t)st_num(o, "_count", 0); s->total = st_num(o, "_total", 0); }

const mod_drv_t DRV_COUNTER = {.type = "counter", .outs = CNT_OUTS, .check = cnt_check, .start = cnt_start, .stop = free_st, .tick = cnt_tick, .out = cnt_out, .cmd = cnt_cmd, .save = cnt_save, .restore = cnt_restore};

/* ================================================================== PID */

typedef struct {
    int in, sp_sig, every, t;
    float sp, kp, ki, kd, lo, hi, integ, prev, out, err;
    bool reverse, first;
} pid_t_;

static const drv_out_t PID_OUTS[] = {{"out", 1}, {"error", 1}, {"setpoint", 1}, {NULL, 0}};

static const char *pid_check(const cfg_t *c, const mod_cfg_t *m) { return drv_signal(c, m, "input") < 0 ? "choose the measured signal (input)" : NULL; }

static void *pid_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    pid_t_ *s = drv_alloc(sizeof(pid_t_));
    if (!s) DRV_ERR("no memory");
    s->in = drv_signal(c, m, "input");
    s->sp_sig = drv_signal(c, m, "setpoint_signal");
    s->sp = (float)drv_num(m, "setpoint", 50);
    s->kp = (float)drv_num(m, "kp", 2);
    s->ki = (float)drv_num(m, "ki", 0.1);
    s->kd = (float)drv_num(m, "kd", 0);
    s->lo = (float)drv_num(m, "out_min", 0);
    s->hi = (float)drv_num(m, "out_max", 100);
    s->reverse = drv_bool(m, "reverse", false);   /* cooling: more output lowers the value */
    s->every = (int)fmax(50, drv_num(m, "interval_ms", 500));
    s->first = true;
    return s;
}

static void pid_tick(void *st, uint32_t dt)
{
    pid_t_ *s = st;
    if ((s->t += (int)dt) < s->every) return;
    float h = s->t / 1000.0f;
    s->t = 0;
    float sp = s->sp_sig >= 0 ? sig_value(s->sp_sig) : s->sp;
    float pv = sig_value(s->in);
    float e = s->reverse ? pv - sp : sp - pv;
    float d = s->first ? 0 : (e - s->err) / h;
    s->first = false;
    float tryi = s->integ + e * h;
    float u = s->kp * e + s->ki * tryi + s->kd * d;
    if ((u < s->hi || e < 0) && (u > s->lo || e > 0)) s->integ = tryi;   /* anti-windup */
    u = s->kp * e + s->ki * s->integ + s->kd * d;
    s->out = fminf(s->hi, fmaxf(s->lo, u));
    s->err = e;
}

static float pid_out(void *st, int i)
{
    pid_t_ *s = st;
    return i == 0 ? roundf(s->out * 10) / 10 : i == 1 ? s->err : (s->sp_sig >= 0 ? sig_value(s->sp_sig) : s->sp);
}

static const char *pid_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    pid_t_ *s = st;
    cJSON *v = cJSON_GetObjectItem(args, "value");
    if (!strcmp(action, "setpoint") && cJSON_IsNumber(v)) { s->sp = (float)v->valuedouble; return NULL; }
    if (!strcmp(action, "reset")) { s->integ = 0; s->first = true; return NULL; }
    return "pid: setpoint {value} / reset";
}

static void pid_save(void *st, cJSON *o) { pid_t_ *s = st; cJSON_AddNumberToObject(o, "sp", s->sp); cJSON_AddNumberToObject(o, "_i", s->integ); }
static void pid_restore(void *st, cJSON *o) { pid_t_ *s = st; s->sp = (float)st_num(o, "sp", s->sp); s->integ = (float)st_num(o, "_i", 0); }

const mod_drv_t DRV_PID = {.type = "pid", .outs = PID_OUTS, .check = pid_check, .start = pid_start, .stop = free_st, .tick = pid_tick, .out = pid_out, .cmd = pid_cmd, .save = pid_save, .restore = pid_restore};

/* ================================================================== thermostat */

typedef struct {
    int in, sp_sig, en_sig;
    float sp, hyst;
    bool cool, on;
    uint32_t min_on, min_off, since;
} th_t;

static const drv_out_t TH_OUTS[] = {{"on", 0}, {"setpoint", 1}, {NULL, 0}};

static void *th_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    th_t *s = drv_alloc(sizeof(th_t));
    if (!s) DRV_ERR("no memory");
    s->in = drv_signal(c, m, "input");
    s->sp_sig = drv_signal(c, m, "setpoint_signal");
    s->en_sig = drv_signal(c, m, "enable");
    s->sp = (float)drv_num(m, "setpoint", 22);
    s->hyst = (float)fmax(0, drv_num(m, "hyst", 0.5));
    s->cool = !strcmp(drv_str(m, "mode", "heat"), "cool");
    s->min_on = (uint32_t)(fmax(0, drv_num(m, "min_on_s", 0)) * 1000);
    s->min_off = (uint32_t)(fmax(0, drv_num(m, "min_off_s", 0)) * 1000);
    s->since = UINT32_MAX / 2;
    return s;
}

static void th_tick(void *st, uint32_t dt)
{
    th_t *s = st;
    s->since += dt;
    float sp = s->sp_sig >= 0 ? sig_value(s->sp_sig) : s->sp;
    float v = sig_value(s->in);
    bool want = s->on;
    if (s->en_sig >= 0 && !sig_on(s->en_sig)) want = false;
    else if (s->cool) want = s->on ? v > sp - s->hyst : v > sp + s->hyst;
    else want = s->on ? v < sp + s->hyst : v < sp - s->hyst;
    if (want != s->on && s->since >= (s->on ? s->min_on : s->min_off)) { s->on = want; s->since = 0; }
}

static float th_out(void *st, int i)
{
    th_t *s = st;
    return i == 0 ? s->on : (s->sp_sig >= 0 ? sig_value(s->sp_sig) : s->sp);
}

static const char *th_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    th_t *s = st;
    cJSON *v = cJSON_GetObjectItem(args, "value");
    if (!strcmp(action, "setpoint") && cJSON_IsNumber(v)) { s->sp = (float)v->valuedouble; return NULL; }
    return "thermostat: setpoint {value}";
}

static void th_save(void *st, cJSON *o) { th_t *s = st; cJSON_AddNumberToObject(o, "sp", s->sp); cJSON_AddBoolToObject(o, "on", s->on); }
static void th_restore(void *st, cJSON *o) { th_t *s = st; s->sp = (float)st_num(o, "sp", s->sp); s->on = st_bool(o, "on", false); }

const mod_drv_t DRV_THERMOSTAT = {.type = "thermostat", .outs = TH_OUTS, .check = pid_check, .start = th_start, .stop = free_st, .tick = th_tick, .out = th_out, .cmd = th_cmd, .save = th_save, .restore = th_restore};
