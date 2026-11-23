#include "hw.h"
/*
 * inverter module: hybrid solar inverter over its COM port (PI18: Easun / MPP Solar /
 * Voltronic), or the built-in simulator. Readings are module outputs, so any signal
 * can show them, drive LEDs, or feed load shedding.
 *
 * {"id":"inv","type":"inverter","mode":"sim"|"uart"|"off", "uart":17 (the preset's UART pin, TX gpio),
 *  "poll":true, "interval_ms":5000, "check_crc":true, "feed_grid":true, "rated_va":5000,
 *  "sim":{"pv_w":1200, "grid":false, ...}}       simulator values set by hand (others automatic)
 * mode "remote": {"board":"tor-xxxxxx","signal":"inv_packet"}  the frames come from another
 *  board's inverter module (a signal from its "packet" output) and are decoded here as if
 *  they came from the COM port.
 * Output "packet": the number of the last raw frame; the frame itself is in the signal's
 *  "packet" text (app) and goes to other boards byte for byte.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mbedtls/base64.h"
#include "inverter.h"
#include "link.h"
#include "mod_impl.h"
#include "settings.h"

static const struct { const char *name; bool value; int gs; } OUTS[] = {
    {"frames", 1, -1}, {"grid_ok", 0, -2}, {"export", 0, -3}, {"import", 0, -4},
    {"pv_w", 1, -5}, {"pv_v", 1, GS_PV1_V}, {"grid_v", 1, GS_GRID_V}, {"grid_hz", 1, GS_GRID_HZ},
    {"out_w", 1, GS_OUT_W}, {"out_va", 1, GS_OUT_VA}, {"out_v", 1, GS_OUT_V}, {"out_hz", 1, GS_OUT_HZ},
    {"load_pct", 1, GS_LOAD_PCT}, {"bat_v", 1, GS_BAT_V}, {"bat_chg_a", 1, GS_BAT_CHG_A},
    {"bat_dis_a", 1, GS_BAT_DIS_A}, {"bat_cap", 1, GS_BAT_CAP}, {"temp", 1, GS_TEMP_INV},
    {"packet", 1, -6},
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
static int s_rem_slot = -1;            /* mode "remote": the link to the other board */
static uint32_t s_rem_seq;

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
    if (!strcmp(s, "remote")) return INV_REMOTE;
    return !strcmp(s, "uart") ? INV_UART : !strcmp(s, "off") || !strcmp(s, "emu") ? INV_OFF : INV_SIM;
}

const char *inv_mod_check(const cfg_t *c, const mod_cfg_t *m)
{
    int n = 0;
    for (int i = 0; i < c->nmods; i++) n += c->mods[i].type == MOD_INVERTER;
    if (n > 1) return "only one inverter module";
    cJSON *v = cJSON_GetObjectItem(m->p, "mode");
    if (cJSON_IsString(v) && strcmp(v->valuestring, "uart") && strcmp(v->valuestring, "sim") &&
        strcmp(v->valuestring, "emu") && strcmp(v->valuestring, "off") && strcmp(v->valuestring, "remote"))
        return "inverter: mode off / uart / sim / remote";
    if (mode_of(m) == INV_REMOTE) {
        cJSON *b = cJSON_GetObjectItem(m->p, "board"), *sg = cJSON_GetObjectItem(m->p, "signal");
        if (!cJSON_IsString(b) || strncmp(b->valuestring, "tor-", 4) || strlen(b->valuestring) > 15)
            return "inverter: choose the board whose inverter to take (tor-xxxxxx)";
        if (!strcmp(b->valuestring, device_id())) return "inverter: that is this board";
        if (cJSON_IsString(sg) && (!sg->valuestring[0] || strlen(sg->valuestring) > 15))
            return "inverter: signal id on that board (its \"packet\" signal)";
    }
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
    if (s_rem_slot >= 0) {
        link_packet_close(s_rem_slot);
        s_rem_slot = -1;
    }
    s_rem_seq = 0;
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
        if (ic.mode == INV_REMOTE) {
            cJSON *b = cJSON_GetObjectItem(m->p, "board"), *sg = cJSON_GetObjectItem(m->p, "signal");
            s_rem_slot = link_packet_open(cJSON_IsString(b) ? b->valuestring : "",
                                          cJSON_IsString(sg) && sg->valuestring[0] ? sg->valuestring : "inv_packet");
            if (s_rem_slot < 0) ic.mode = INV_OFF;
        }
    }
    inverter_configure(&ic, &sim);
}

void inv_mod_tick(uint32_t dt)
{
    (void)dt;
    if (s_rem_slot < 0) return;
    static char *t;   /* only the module task; allocated the first time (remote mode only) */
    if (!t) t = malloc(INV_PKT_TEXT_MAX);
    if (t && link_packet_get(s_rem_slot, &s_rem_seq, t, INV_PKT_TEXT_MAX)) inverter_remote_text(t);
}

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
    case -6: return (float)inverter_packet_seq();   /* number of the last raw frame */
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
    char *txt = malloc(INV_PKT_TEXT);
    if (txt && inv_packet_print(txt, INV_PKT_TEXT)) cJSON_AddStringToObject(o, "packet", txt);
    free(txt);
    if (s_rem_slot >= 0) {
        bool on, local;
        int age;
        char err[64];
        link_packet_state(s_rem_slot, &on, &age, &local, err, sizeof(err));
        cJSON *r = cJSON_AddObjectToObject(o, "remote");
        cJSON_AddBoolToObject(r, "online", on);
        cJSON_AddNumberToObject(r, "age_s", age);
        cJSON_AddStringToObject(r, "via", age < 0 ? "—" : local ? "Wi-Fi" : "облако");
        if (err[0]) cJSON_AddStringToObject(r, "error", err);
    }
    return o;
}

static int out_packet(void)
{
    static int k = -2;
    if (k == -2) k = inv_mod_out_index("packet");
    return k;
}

bool inv_sig_is_packet(int i)
{
    const cfg_t *c = cfg_get();
    if (!c || i < 0 || i >= c->nsignals) return false;
    const sig_cfg_t *s = &c->signals[i];
    return s->src == SRC_MODULE && s->src_mod < c->nmods && c->mods[s->src_mod].type == MOD_INVERTER &&
           s->src_out == out_packet();
}

size_t inv_packet_text(char *out, size_t cap)
{
    return inverter_packets_text(out, cap);
}

size_t inv_packet_print(char *out, size_t cap)
{
    uint8_t b[INV_PKT_MAX];
    size_t n, k = 0;
    out[0] = 0;
    if (!inverter_packet(b, sizeof(b), &n)) return 0;
    for (size_t i = 0; i < n && k + 5 < cap; i++) {
        if (b[i] >= 0x20 && b[i] < 0x7F && b[i] != '\\') out[k++] = (char)b[i];
        else k += (size_t)snprintf(out + k, cap - k, "\\x%02X", b[i]);
    }
    out[k] = 0;
    return k;
}
