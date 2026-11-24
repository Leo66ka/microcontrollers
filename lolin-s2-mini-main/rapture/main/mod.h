/*
 * Modules: logic blocks of the sandbox. A module reads signals (or owns pins),
 * runs its logic and offers outputs; any signal can take a module output as its
 * source ({"type":"module","module":"boiler","out":"on"}) and drive pins with it.
 *
 * "modules": [
 *   {"id":"boiler", "type":"channel", "name":"Бойлер", "icon":"heat_pump",
 *    "priority":"low", "shed":"shed", "schedule":{"enabled":true,"on":"08:00","off":"20:00"}},
 *   {"id":"shed", "type":"shedding", "source":"bat", "low":12.0, "high":11.5, "hyst":0.5, "delay_ms":10000},
 *   {"id":"b1", "type":"button", "input":"btn", "action":"toggle", "target":"boiler", "minutes":30},
 *   {"id":"pump", "type":"pump_guard", "pressure":14, "button":10, "pump":15, ...},   (ULP)
 *   {"id":"inv", "type":"inverter", "mode":"sim", "uart":17, ...},
 *   {"id":"and1", "type":"logic", "op":"and", "inputs":["a","b"]},
 *   {"id":"d1", "type":"delay", "input":"x", "on_ms":1000, "off_ms":0}
 * ]
 *
 * The board describes every module type (parameters, outputs, actions) in
 * get_hw "modules": the app builds its editor from that, so new types need no
 * app update.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

#define MOD_MAX      24
#define MOD_MAX_OUTS 96   /* the inverter has ~60 outputs */

typedef enum {
    MOD_CHANNEL, MOD_SHEDDING, MOD_BUTTON, MOD_LOGIC, MOD_DELAY, MOD_PUMP, MOD_INVERTER,
    MOD_DRV,       /* a driver from mod_drv.h: attachments, protocols, time, links */
    MOD_TYPES
} mod_type_t;

struct cfg;     /* cfg.h */
struct mod_drv; /* mod_drv.h */

typedef struct {
    char       id[16];
    char       name[64];   /* UTF-8: 31 Cyrillic letters */
    char       icon[24];
    mod_type_t type;
    const struct mod_drv *drv;   /* MOD_DRV */
    cJSON     *p;          /* its parameters (owned copy of the preset entry) */
} mod_cfg_t;

const char *mod_type_str(mod_type_t t);
const char *mod_type_name(const mod_cfg_t *m);   /* "channel", "ds18b20", ... */
int mod_type_parse(const char *s);   /* MOD_DRV for any driver type */

/* cfg.c: checks a module entry against the whole preset (signals, pins, other modules) */
const char *mod_check(const struct cfg *c, int index);
/* GPIOs a module drives itself (pump_guard: its ULP pins), -1 terminated */
int mod_owned_gpios(const mod_cfg_t *m, int *out, int max);
/* output name -> index, -1 if the module has no such output */
int mod_out_index(const mod_cfg_t *m, const char *name);
bool mod_out_is_value(const mod_cfg_t *m, int out);

void  mod_init(void);
void  mod_pause(void);
void  mod_apply(const struct cfg *c);     /* resumes */
/* new parameters for module i, same id and type (takes params): only it restarts */
void  mod_replace(int i, cJSON *params);
void  mod_tick(uint32_t dt_ms);           /* sig.c, every 10 ms, before signals are computed */
float mod_out(int module, int out);

/* NULL = ok; *reply (may stay NULL) carries data back to the app */
const char *mod_cmd(const char *id, const char *action, cJSON *args, cJSON **reply);
cJSON *mod_status_json(void);
size_t mod_catalog_size(void);                            /* module catalog: JSON array text in flash */
size_t mod_catalog_read(char *dst, size_t off, size_t n);  /* a slice, whole UTF-8 letters; returns its length */
