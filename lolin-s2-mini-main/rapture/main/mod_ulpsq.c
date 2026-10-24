/* "ulp_square": square wave on an RTC pin, made by the ULP coprocessor (S2 / S3).
 * A LED on it blinks while the ULP lives: the ULP also watches the main CPU and
 * resets the chip when it hangs (see health.c), so this shows the guard works. */
#include <stdio.h>
#include "sdkconfig.h"
#include "mod_drv.h"
#if CONFIG_ULP_COPROC_ENABLED
#include "ulp_link.h"
#endif

typedef struct {
    int pin;
    uint32_t half_ms;
} sq_t;

static bool s_used;

static const char *sq_check(const cfg_t *c, const mod_cfg_t *m)
{
#if !CONFIG_ULP_COPROC_ENABLED
    return "the ULP coprocessor is on ESP32-S2 / S3 only";
#else
    const char *e = drv_check_gpio(m, "pin", true, true, true, false);
    if (e) return e;
    double f = drv_num(m, "freq", 1);
    if (f < 0.05 || f > 50) return "frequency: 0.05 … 50 Hz";
    return NULL;
#endif
}

static int sq_gpios(const mod_cfg_t *m, int *out, int max)
{
    return drv_add_gpio(out, 0, max, drv_gpio(m, "pin"));
}

static void *sq_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
#if !CONFIG_ULP_COPROC_ENABLED
    DRV_ERR("the ULP coprocessor is on ESP32-S2 / S3 only");
#else
    if (s_used) DRV_ERR("one ULP square wave per board");
    sq_t *s = drv_alloc(sizeof(sq_t));
    if (!s) DRV_ERR("no memory");
    s->pin = drv_gpio(m, "pin");
    double f = drv_num(m, "freq", 1);
    s->half_ms = (uint32_t)(500.0 / f + 0.5);
    if (s->half_ms < 10) s->half_ms = 10;
    ulp_link_set_square((uint32_t)s->pin, s->half_ms);
    s_used = true;
    return s;
#endif
}

static void sq_stop(void *st)
{
#if CONFIG_ULP_COPROC_ENABLED
    ulp_link_set_square(0, 500);
#endif
    s_used = false;
    free(st);
}

static void sq_tick(void *st, uint32_t dt) {}

static float sq_out(void *st, int i)
{
#if CONFIG_ULP_COPROC_ENABLED
    return i == 0 && ulp_link_square_pin() != 0;
#else
    return 0;
#endif
}

static void sq_info(void *st, cJSON *o)
{
    sq_t *s = st;
    cJSON_AddNumberToObject(o, "half_period_ms", s->half_ms);
#if CONFIG_ULP_COPROC_ENABLED
    cJSON_AddBoolToObject(o, "running", ulp_link_square_pin() == (uint32_t)s->pin);
    cJSON_AddNumberToObject(o, "ulp_resets", ulp_link_wdt_resets());
#endif
}

static const drv_out_t SQ_OUTS[] = {{"running", false}, {NULL}};

const mod_drv_t DRV_ULP_SQUARE = {
    .type = "ulp_square",
    .outs = SQ_OUTS,
    .check = sq_check,
    .gpios = sq_gpios,
    .start = sq_start,
    .stop = sq_stop,
    .tick = sq_tick,
    .out = sq_out,
    .info = sq_info,
};
