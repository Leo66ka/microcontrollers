#include "hw.h"
/*
 * inverter module: hybrid solar inverter over its COM port (PI18: Easun / MPP Solar /
 * Voltronic), or the built-in simulator. Readings are module outputs, so any signal
 * can show them, drive LEDs, or feed load shedding.
 *
 * {"id":"inv","type":"inverter","mode":"sim"|"uart"|"off", "uart":17 (the preset's UART pin, TX gpio),
 *  "poll":true, "interval_ms":5000, "check_crc":true, "feed_grid":true, "rated_va":5000,
 *  "sim":{"pv_w":1200, "grid":false, ...}}       simulator values set by hand (others automatic)
 */
#include <string.h>
#include "inverter.h"
#include "mod_impl.h"

static const struct { const char *name; bool value; int gs; } OUTS[] = {
    {"frames", 1, -1}, {"grid_ok", 0, -2}, {"export", 0, -3}, {"import", 0, -4},
    {"pv_w", 1, -5}, {"pv_v", 1, GS_PV1_V}, {"grid_v", 1, GS_GRID_V}, {"grid_hz", 1, GS_GRID_HZ},
    {"out_w", 1, GS_OUT_W}, {"out_va", 1, GS_OUT_VA}, {"out_v", 1, GS_OUT_V}, {"out_hz", 1, GS_OUT_HZ},
    {"load_pct", 1, GS_LOAD_PCT}, {"bat_v", 1, GS_BAT_V}, {"bat_chg_a", 1, GS_BAT_CHG_A},
    {"bat_dis_a", 1, GS_BAT_DIS_A}, {"bat_cap", 1, GS_BAT_CAP}, {"temp", 1, GS_TEMP_INV},
};
#define NOUTS (int)(sizeof(OUTS) / sizeof(OUTS[0]))
/* GS fields sent in 0.1 units */
static bool tenth(int gs)
{
    return gs == GS_GRID_V || gs == GS_GRID_HZ || gs == GS_OUT_V || gs == GS_OUT_HZ || gs == GS_BAT_V || gs == GS_PV1_V;
}

/* "ok" (fresh data) was a listed output before fw 1.0.4: presets made then still bind
 * signals to it, so it stays as a hidden output after the listed ones */
#define OUT_OK_HIDDEN NOUTS

int inv_mod_out_index(const char *name)
{
    for (int i = 0; i < NOUTS; i++) if (!strcmp(OUTS[i].name, name)) return i;
    if (!strcmp(name, "ok")) return OUT_OK_HIDDEN;
    return -1;
}
const char *inv_mod_out_name(int i) { return i >= 0 && i < NOUTS ? OUTS[i].name : NULL; }
bool inv_mod_out_is_value(int i) { return i >= 0 && i < NOUTS && OUTS[i].value; }

static bool s_have;

static int uart_pin(const cfg_t *c, int gpio)
{
    for (int i = 0; i < c->npins; i++) {
        if (c->pins[i].type == PIN_UART && c->pins[i].gpio[0] == gpio) return i;
    }
    return -1;
}

static uint32_t mode_of(const mod_cfg_t *m)
{
    cJSON *v = cJSON_GetObjectItem(m->p, "mode");
    const char *s = cJSON_IsString(v) ? v->valuestring : "sim";
    /* "emu" (replaying a recorded inverter, removed in fw 1.0.7) may still be in
     * saved presets: it loads as "off" */
    return !strcmp(s, "uart") ? INV_UART : !strcmp(s, "off") || !strcmp(s, "emu") ? INV_OFF : INV_SIM;
}

const char *inv_mod_check(const cfg_t *c, const mod_cfg_t *m)
{
    int n = 0;
    for (int i = 0; i < c->nmods; i++) n += c->mods[i].type == MOD_INVERTER;
    if (n > 1) return "only one inverter module";
    cJSON *v = cJSON_GetObjectItem(m->p, "mode");
    if (cJSON_IsString(v) && strcmp(v->valuestring, "uart") && strcmp(v->valuestring, "sim") &&
        strcmp(v->valuestring, "emu") && strcmp(v->valuestring, "off"))
        return "inverter: mode off / uart / sim";
    if (mode_of(m) == INV_UART) {
        cJSON *u = cJSON_GetObjectItem(m->p, "uart");
        if (!cJSON_IsNumber(u) || uart_pin(c, (int)u->valuedouble) < 0)
            return "inverter: add a UART pin (TX + RX) and choose it";
    }
    inverter_sim_t sim = {0};
    cJSON *sv = cJSON_GetObjectItem(m->p, "sim");
    if (cJSON_IsObject(sv)) {
        const char *e = inverter_sim_from_json(&sim, sv);
        if (e) return e;
    }
    return NULL;
}

void inv_mod_init(void) { inverter_start(); }

void inv_mod_apply(const cfg_t *c, const mod_cfg_t *m)
{
    inverter_cfg_t ic = {0};
    inverter_sim_t sim = {0};
    s_have = m != NULL;
    if (m) {
        ic.mode = mode_of(m);
        cJSON *u = cJSON_GetObjectItem(m->p, "uart");
        int pi = cJSON_IsNumber(u) ? uart_pin(c, (int)u->valuedouble) : -1;
        if (pi >= 0) {
            ic.tx_pin = c->pins[pi].gpio[0];
            ic.rx_pin = c->pins[pi].gpio[1];
            ic.port_plus1 = (uint32_t)(hw_uart_port(c, pi) + 1);
        } else if (ic.mode == INV_UART) {
            ic.mode = INV_OFF;
        }
        cJSON *v;
        ic.poll = !cJSON_IsFalse(cJSON_GetObjectItem(m->p, "poll"));
        ic.check_crc = !cJSON_IsFalse(cJSON_GetObjectItem(m->p, "check_crc"));
        ic.feed_grid = !cJSON_IsFalse(cJSON_GetObjectItem(m->p, "feed_grid"));
        v = cJSON_GetObjectItem(m->p, "interval_ms");
        ic.interval_ms = cJSON_IsNumber(v) ? (uint32_t)v->valuedouble : 5000;
        if (ic.interval_ms < 1000) ic.interval_ms = 1000;
        v = cJSON_GetObjectItem(m->p, "rated_va");
        ic.rated_va = cJSON_IsNumber(v) ? (uint32_t)v->valuedouble : 5000;
        cJSON *sv = cJSON_GetObjectItem(m->p, "sim");
        if (cJSON_IsObject(sv)) inverter_sim_from_json(&sim, sv);
    }
    inverter_configure(&ic, &sim);
}

void inv_mod_tick(uint32_t dt) { (void)dt; }

float inv_mod_out(int i)
{
    if (!s_have || i < 0 || i > OUT_OK_HIDDEN) return 0;
    bool ok = inverter_valid();
    if (i == OUT_OK_HIDDEN) return ok;
    int gs = OUTS[i].gs;
    switch (gs) {
    case -1: return (float)inverter_frames();   /* decoded packets, counts on even when stale */
    case -2: return ok && inverter_get(GS_GRID_V) > 500;
    case -3: return ok && inverter_get(GS_LINE_DIR) == 2;
    case -4: return ok && inverter_get(GS_LINE_DIR) == 1;
    case -5: return ok ? (float)(inverter_get(GS_PV1_W) + inverter_get(GS_PV2_W)) : 0;
    default: {
        if (!ok) return 0;
        int v = inverter_get(gs);
        return tenth(gs) ? v / 10.0f : (float)v;
    }
    }
}

const char *inv_mod_cmd(const char *action, cJSON *args)
{
    if (!s_have) return "no inverter module";
    if (!strcmp(action, "sim")) {
        inverter_sim_t sim = *inverter_sim();
        if (cJSON_IsTrue(cJSON_GetObjectItem(args, "reset"))) sim.manual = 0;
        cJSON *vals = cJSON_GetObjectItem(args, "values");
        if (cJSON_IsObject(vals)) {
            const char *e = inverter_sim_from_json(&sim, vals);
            if (e) return e;
        }
        inverter_set_sim(&sim);   /* live; put them into the preset ("sim") to keep them */
        return NULL;
    }
    return "inverter: sim {values, reset}";
}

cJSON *inv_mod_info_json(void)
{
    cJSON *o = inverter_status_json();
    cJSON_AddItemToObject(o, "sim", inverter_sim_json());
    cJSON_AddNumberToObject(o, "rated_va", inverter_cfg()->rated_va);
    return o;
}
