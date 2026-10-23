/*
 * Module drivers: one per attachment / protocol / smart function (sensors,
 * actuators, inputs, buses, time, links to other boards). A driver is a table
 * of callbacks; mod.c runs them like the built-in module types:
 *
 *   check  - the module entry is valid against the whole preset (NULL = ok)
 *   gpios  - GPIOs the module drives itself (must not be preset pins)
 *   start  - set up the hardware, return its state (NULL + err = failed)
 *   stop   - let go of the hardware (before another preset is applied)
 *   tick   - every 10 ms in the signal task: never block for long
 *   out    - value of output i (bool outputs: 0 / 1)
 *   cmd    - an action from the app (NULL = ok); *reply may get data back
 *   info   - extra live fields for the app (status "info")
 *   save / restore - the module's state (latched outputs, counters, positions,
 *            timers...) kept in NVS across power cuts. Keys starting with "_"
 *            change often (counters): saved at most every 2 minutes; other
 *            keys are saved 2 s after they change.
 *
 * Every driver is described for the app's editor in drv_catalog.json (params,
 * outputs, actions, wiring notes), so new drivers need no app update.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "cJSON.h"
#include "cfg.h"
#include "mod.h"

typedef struct {
    const char *name;
    bool value;   /* number (true) or on/off */
} drv_out_t;

typedef struct mod_drv {
    const char *type;
    const drv_out_t *outs;   /* {NULL} terminated */
    const char *(*check)(const cfg_t *c, const mod_cfg_t *m);
    int   (*gpios)(const mod_cfg_t *m, int *out, int max);
    void *(*start)(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen);
    void  (*stop)(void *st);
    void  (*tick)(void *st, uint32_t dt_ms);
    float (*out)(void *st, int i);
    const char *(*cmd)(void *st, const char *action, cJSON *args, cJSON **reply);
    void  (*info)(void *st, cJSON *o);
    void  (*save)(void *st, cJSON *o);
    void  (*restore)(void *st, cJSON *o);
} mod_drv_t;

const mod_drv_t *mod_drv_find(const char *type);

/* ------------------------------------------------------------------ helpers for drivers */

double drv_num(const mod_cfg_t *m, const char *k, double def);
bool   drv_bool(const mod_cfg_t *m, const char *k, bool def);
const char *drv_str(const mod_cfg_t *m, const char *k, const char *def);
int    drv_gpio(const mod_cfg_t *m, const char *k);            /* -1 = not set */
int    drv_gpios(const mod_cfg_t *m, const char *k, int *out, int max);   /* list of GPIOs */
int    drv_signal(const cfg_t *c, const mod_cfg_t *m, const char *k);    /* signal index, -1 */
int    drv_pin(const cfg_t *c, const mod_cfg_t *m, const char *k, pin_type_t t);   /* preset pin entry by first GPIO, -1 */
/* pins: exists, free of other uses is checked by cfg.c; this checks the role */
const char *drv_check_gpio(const mod_cfg_t *m, const char *k, bool need, bool output, bool rtc, bool adc);
int    drv_add_gpio(int *out, int n, int max, int g);
void  *drv_alloc(size_t size);   /* zeroed, PSRAM when there is some */

/* reading saved state (restore) */
static inline double st_num(cJSON *o, const char *k, double d)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : d;
}
static inline bool st_bool(cJSON *o, const char *k, bool d)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsBool(v) ? cJSON_IsTrue(v) : d;
}

#define DRV_ERR(...) do { snprintf(err, errlen, __VA_ARGS__); return NULL; } while (0)
