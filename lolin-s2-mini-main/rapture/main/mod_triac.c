/* "triac": power control of a load through a TRIAC, phase angle (S2 / S3, ULP).
 *
 * A zero-cross detector on the mains (opto) gives a pulse each time the voltage
 * passes zero: 100 pulses a second at 50 Hz. The front of a pulse starts a half
 * period. The ULP measures it and splits it into "steps" graduations; with n of
 * them open, the gate pulse comes after (steps - n) graduations and lasts one.
 * Pulses must come at the mains frequency (within "tolerance") for "sync_s"
 * seconds before the gate works; a missing or wrong pulse closes it at once and
 * synchronisation starts over.
 *
 * Power 0..100 % comes from a signal ("input") or the "set" action.
 * The timing is done by the ULP alone: it keeps going while the main CPU is busy.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "sdkconfig.h"
#include "mod_drv.h"
#include "sig.h"
#if CONFIG_ULP_COPROC_TYPE_RISCV
#include "ulp_link.h"
#endif

#define NO_ULP "needs the ULP-RISC-V coprocessor: ESP32-S2 / S3 only"

typedef struct {
    int sig;
    uint32_t steps;
    float power;      /* 0..100 % */
} tr_t;

static bool s_used;

static const char *tr_check(const cfg_t *c, const mod_cfg_t *m)
{
#if !CONFIG_ULP_COPROC_TYPE_RISCV
    return NO_ULP;
#else
    const char *e = drv_check_gpio(m, "zc", true, false, true, false);
    if (!e) e = drv_check_gpio(m, "gate", true, true, true, false);
    if (e) return e;
    if (drv_gpio(m, "zc") == drv_gpio(m, "gate")) return "zero-cross input and gate must be different pins";
    double st = drv_num(m, "steps", 20);
    if (st < 2 || st > 200) return "graduations: 2 … 200";
    double hz = drv_num(m, "mains_hz", 50);
    if (hz < 40 || hz > 70) return "mains frequency: 40 … 70 Hz";
    double tol = drv_num(m, "tolerance", 10);
    if (tol < 1 || tol > 30) return "frequency tolerance: 1 … 30 %";
    double sy = drv_num(m, "sync_s", 2);
    if (sy < 0.1 || sy > 60) return "synchronisation: 0.1 … 60 s";
    return NULL;
#endif
}

static int tr_gpios(const mod_cfg_t *m, int *out, int max)
{
    int n = drv_add_gpio(out, 0, max, drv_gpio(m, "zc"));
    return drv_add_gpio(out, n, max, drv_gpio(m, "gate"));
}

static void *tr_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
#if !CONFIG_ULP_COPROC_TYPE_RISCV
    DRV_ERR(NO_ULP);
#else
    if (s_used) DRV_ERR("one TRIAC regulator per board");
    tr_t *s = drv_alloc(sizeof(tr_t));
    if (!s) DRV_ERR("no memory");
    s->sig = drv_signal(c, m, "input");
    s->steps = (uint32_t)drv_num(m, "steps", 20);
    s->power = (float)fmin(100, fmax(0, drv_num(m, "start", 0)));
    const char *pull = drv_str(m, "pull", "up");
    triac_cfg_t t = {
        .zc = (uint32_t)drv_gpio(m, "zc"),
        .gate = (uint32_t)drv_gpio(m, "gate"),
        .flags = (strcmp(drv_str(m, "zc_pulse", "low"), "high") ? 0 : TRF_ZC_HIGH) |
                 (strcmp(drv_str(m, "gate_level", "high"), "low") ? 0 : TRF_GATE_LOW) |
                 (!strcmp(pull, "up") ? TRF_PULLUP : 0) | (!strcmp(pull, "down") ? TRF_PULLDOWN : 0),
        .steps = s->steps,
        .hz = (float)drv_num(m, "mains_hz", 50),
        .tol = (float)drv_num(m, "tolerance", 10) / 100.0f,
        .sync_s = (float)drv_num(m, "sync_s", 2),
    };
    ulp_link_set_triac(&t);
    s_used = true;
    return s;
#endif
}

static void tr_stop(void *st)
{
#if CONFIG_ULP_COPROC_TYPE_RISCV
    ulp_link_set_triac(NULL);
#endif
    s_used = false;
    free(st);
}

static __attribute__((unused)) uint32_t open_steps(const tr_t *s) { return (uint32_t)lroundf(s->power * s->steps / 100.0f); }

static void tr_tick(void *st, uint32_t dt)
{
    tr_t *s = st;
    if (s->sig >= 0) s->power = fminf(100, fmaxf(0, sig_value(s->sig)));
#if CONFIG_ULP_COPROC_TYPE_RISCV
    ulp_link_triac_level(open_steps(s));
    ulp_link_triac_tick();
#endif
}

/* power, open graduations, mains frequency, synchronised, lock losses */
static const drv_out_t TR_OUTS[] = {{"power", 1}, {"level", 1}, {"freq", 1}, {"synced", 0}, {"losses", 1}, {NULL, 0}};

static float tr_out(void *st, int i)
{
#if CONFIG_ULP_COPROC_TYPE_RISCV
    tr_t *s = st;
    triac_status_t ts;
    ulp_link_triac_status(&ts);
    switch (i) {
    case 0: return s->power;
    case 1: return (float)open_steps(s);
    case 2: return roundf(ts.freq * 100) / 100;
    case 3: return ts.state == TR_LOCKED;
    case 4: return (float)ts.losses;
    }
#endif
    return 0;
}

static const char *tr_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    tr_t *s = st;
    if (strcmp(action, "set")) return "triac: set {power}";
    if (s->sig >= 0) return "the power comes from a signal";
    cJSON *p = cJSON_GetObjectItem(args, "power");
    if (!cJSON_IsNumber(p)) return "power required (0 … 100 %)";
    s->power = (float)fmin(100, fmax(0, p->valuedouble));
    return NULL;
}

static void tr_info(void *st, cJSON *o)
{
#if CONFIG_ULP_COPROC_TYPE_RISCV
    static const char *const names[] = {"off", "no_signal", "sync", "locked"};
    triac_status_t ts;
    ulp_link_triac_status(&ts);
    cJSON_AddStringToObject(o, "state", ts.state < 4 ? names[ts.state] : "?");
    cJSON_AddNumberToObject(o, "freq", roundf(ts.freq * 100) / 100);
    cJSON_AddNumberToObject(o, "pulses", ts.edges);
    cJSON_AddNumberToObject(o, "gate_pulses", ts.fires);
    cJSON_AddNumberToObject(o, "losses", ts.losses);
    cJSON_AddNumberToObject(o, "noise", ts.noise);
#endif
}

static void tr_save(void *st, cJSON *o) { tr_t *s = st; if (s->sig < 0) cJSON_AddNumberToObject(o, "power", s->power); }
static void tr_restore(void *st, cJSON *o)
{
    tr_t *s = st;
    if (s->sig < 0) s->power = (float)fmin(100, fmax(0, st_num(o, "power", s->power)));
}

const mod_drv_t DRV_TRIAC = {
    .type = "triac",
    .outs = TR_OUTS,
    .check = tr_check,
    .gpios = tr_gpios,
    .start = tr_start,
    .stop = tr_stop,
    .tick = tr_tick,
    .out = tr_out,
    .cmd = tr_cmd,
    .info = tr_info,
    .save = tr_save,
    .restore = tr_restore,
};
