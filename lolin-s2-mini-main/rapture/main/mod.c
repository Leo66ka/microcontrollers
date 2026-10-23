#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "cfg.h"
#include "clock.h"
#include "mod.h"
#include "mod_drv.h"
#include "mod_impl.h"
#include "sig.h"

static const char *TAG = "mod";

static const char *const TYPE_STR[MOD_TYPES] = {"channel", "shedding", "button", "logic", "delay", "pump_guard", "inverter", "driver"};

/* outputs of each type: name, value (number) or bool */
typedef struct { const char *name; bool value; } out_t;
static const out_t OUT_CHANNEL[] = {{"on", 0}, {"requested", 0}, {"manual", 0}, {"shed", 0}, {"timer_left_s", 1}, {NULL, 0}};
static const out_t OUT_SHED[] = {{"level", 1}, {"low", 0}, {"high", 0}, {"value", 1}, {NULL, 0}};
static const out_t OUT_BUTTON[] = {{"pressed", 0}, {"presses", 1}, {NULL, 0}};
static const out_t OUT_LOGIC[] = {{"out", 0}, {NULL, 0}};
static const out_t OUT_DELAY[] = {{"out", 0}, {NULL, 0}};
static const out_t *const OUTS[MOD_TYPES] = {OUT_CHANNEL, OUT_SHED, OUT_BUTTON, OUT_LOGIC, OUT_DELAY, NULL, NULL, NULL};

const char *mod_type_str(mod_type_t t) { return t < MOD_TYPES ? TYPE_STR[t] : "?"; }

const char *mod_type_name(const mod_cfg_t *m)
{
    return m->type == MOD_DRV && m->drv ? m->drv->type : mod_type_str(m->type);
}

int mod_type_parse(const char *s)
{
    for (int i = 0; s && i < MOD_DRV; i++) if (!strcmp(s, TYPE_STR[i])) return i;
    return s && mod_drv_find(s) ? MOD_DRV : -1;
}

static int drv_nouts(const mod_drv_t *d)
{
    int n = 0;
    while (d && d->outs && d->outs[n].name) n++;
    return n;
}

int mod_out_index(const mod_cfg_t *m, const char *name)
{
    mod_type_t t = m->type;
    if (t == MOD_PUMP) return pump_mod_out_index(name);
    if (t == MOD_INVERTER) return inv_mod_out_index(name);
    if (t == MOD_DRV) {
        for (int i = 0; i < drv_nouts(m->drv); i++) if (!strcmp(m->drv->outs[i].name, name)) return i;
        return -1;
    }
    for (int i = 0; t < MOD_TYPES && OUTS[t] && OUTS[t][i].name; i++) if (!strcmp(OUTS[t][i].name, name)) return i;
    return -1;
}

bool mod_out_is_value(const mod_cfg_t *m, int out)
{
    mod_type_t t = m->type;
    if (t == MOD_PUMP) return pump_mod_out_is_value(out);
    if (t == MOD_INVERTER) return inv_mod_out_is_value(out);
    if (t == MOD_DRV) return out >= 0 && out < drv_nouts(m->drv) && m->drv->outs[out].value;
    return t < MOD_TYPES && OUTS[t] && out >= 0 && OUTS[t][out].value;
}

static const char *out_name(const mod_cfg_t *m, int i)
{
    mod_type_t t = m->type;
    if (t == MOD_PUMP) return pump_mod_out_name(i);
    if (t == MOD_INVERTER) return inv_mod_out_name(i);
    if (t == MOD_DRV) return i < drv_nouts(m->drv) ? m->drv->outs[i].name : NULL;
    return OUTS[t] && OUTS[t][i].name ? OUTS[t][i].name : NULL;
}

/* ------------------------------------------------------------------ parameter helpers */

static double pnum(const mod_cfg_t *m, const char *k, double def)
{
    cJSON *v = cJSON_GetObjectItem(m->p, k);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

static const char *pstr(const mod_cfg_t *m, const char *k, const char *def)
{
    cJSON *v = cJSON_GetObjectItem(m->p, k);
    return cJSON_IsString(v) ? v->valuestring : def;
}

static int sig_ref(const cfg_t *c, const char *id)
{
    for (int i = 0; id && i < c->nsignals; i++) if (!strcmp(c->signals[i].id, id)) return i;
    return -1;
}

static int mod_ref(const cfg_t *c, const char *id, mod_type_t want)
{
    for (int i = 0; id && i < c->nmods; i++) {
        if (!strcmp(c->mods[i].id, id) && (want == MOD_TYPES || c->mods[i].type == want)) return i;
    }
    return -1;
}

static int hhmm(const char *s)
{
    unsigned h, m;
    if (!s || sscanf(s, "%u:%u", &h, &m) != 2 || h > 23 || m > 59) return -1;
    return (int)(h * 60 + m);
}

static char s_err[160];

/* name / icon from the parameters after a live change */
static void jstr_name(mod_cfg_t *m)
{
    cJSON *n = cJSON_GetObjectItem(m->p, "name"), *ic = cJSON_GetObjectItem(m->p, "icon");
    if (cJSON_IsString(n)) {
        snprintf(m->name, sizeof(m->name), "%s", n->valuestring);
        /* too long: cut at a whole UTF-8 letter, a half one breaks the JSON */
        const char *src = n->valuestring;
        size_t l = strlen(m->name);
        if (strlen(src) > l) {
            while (l && ((uint8_t)src[l] & 0xC0) == 0x80) l--;
            m->name[l] = 0;
        }
    }
    if (cJSON_IsString(ic)) snprintf(m->icon, sizeof(m->icon), "%s", ic->valuestring);
}
#define FAIL(...) do { snprintf(s_err, sizeof(s_err), __VA_ARGS__); return s_err; } while (0)

/* ------------------------------------------------------------------ checks */

const char *mod_check(const cfg_t *c, int index)
{
    const mod_cfg_t *m = &c->mods[index];
    const char *n = m->name[0] ? m->name : m->id;
    /* one UART, one user: two modules on the same port would garble each other */
    cJSON *u = cJSON_GetObjectItem(m->p, "uart");
    if (cJSON_IsNumber(u) && u->valuedouble > 0) {
        for (int k = 0; k < index; k++) {
            cJSON *u2 = cJSON_GetObjectItem(c->mods[k].p, "uart");
            if (cJSON_IsNumber(u2) && u2->valuedouble == u->valuedouble)
                FAIL("%s: this UART is already used by %s", n, c->mods[k].name[0] ? c->mods[k].name : c->mods[k].id);
        }
    }
    switch (m->type) {
    case MOD_CHANNEL: {
        const char *pr = pstr(m, "priority", "low");
        if (strcmp(pr, "low") && strcmp(pr, "high") && strcmp(pr, "absolute")) FAIL("%s: priority low / high / absolute", n);
        const char *sh = pstr(m, "shed", NULL);
        if (sh && sh[0] && mod_ref(c, sh, MOD_SHEDDING) < 0) FAIL("%s: no load shedding module \"%s\"", n, sh);
        cJSON *sc = cJSON_GetObjectItem(m->p, "schedule");
        if (cJSON_IsObject(sc) && cJSON_IsTrue(cJSON_GetObjectItem(sc, "enabled"))) {
            cJSON *on = cJSON_GetObjectItem(sc, "on"), *off = cJSON_GetObjectItem(sc, "off");
            if (hhmm(cJSON_IsString(on) ? on->valuestring : NULL) < 0 || hhmm(cJSON_IsString(off) ? off->valuestring : NULL) < 0)
                FAIL("%s: schedule times as HH:MM", n);
        }
        break;
    }
    case MOD_SHEDDING: {
        int s = sig_ref(c, pstr(m, "source", NULL));
        if (s < 0) FAIL("%s: choose the voltage signal (source)", n);
        if (!c->signals[s].is_value) FAIL("%s: source must be a number signal", n);
        double lo = pnum(m, "low", 0), hi = pnum(m, "high", 0);
        if (lo && hi && hi > lo) FAIL("%s: \"high\" sheds more, it must be below \"low\"", n);
        break;
    }
    case MOD_BUTTON: {
        int s = sig_ref(c, pstr(m, "input", NULL));
        if (s < 0) FAIL("%s: choose the input signal", n);
        const char *a = pstr(m, "action", "toggle");
        static const char *const acts[] = {"toggle", "on", "off", "timer", "all_off"};
        bool ok = false;
        for (int i = 0; i < 5; i++) ok |= !strcmp(a, acts[i]);
        if (!ok) FAIL("%s: action toggle / on / off / timer / all_off", n);
        if (strcmp(a, "all_off")) {
            const char *t = pstr(m, "target", NULL);
            int sg = sig_ref(c, t);
            if (mod_ref(c, t, MOD_CHANNEL) < 0 && (sg < 0 || c->signals[sg].src != SRC_MANUAL))
                FAIL("%s: target must be a channel module or a manual signal", n);
            if (!strcmp(a, "timer") && mod_ref(c, t, MOD_CHANNEL) < 0) FAIL("%s: timer needs a channel module as target", n);
        }
        break;
    }
    case MOD_LOGIC: {
        const char *op = pstr(m, "op", "and");
        static const char *const ops[] = {"and", "or", "xor", "nand", "nor", "not"};
        bool ok = false;
        for (int i = 0; i < 6; i++) ok |= !strcmp(op, ops[i]);
        if (!ok) FAIL("%s: op and / or / xor / nand / nor / not", n);
        cJSON *in = cJSON_GetObjectItem(m->p, "inputs"), *it;
        int k = 0;
        cJSON_ArrayForEach(it, in) {
            if (!cJSON_IsString(it) || sig_ref(c, it->valuestring) < 0) FAIL("%s: unknown input signal", n);
            k++;
        }
        if (k < 1 || k > 8) FAIL("%s: 1..8 inputs", n);
        break;
    }
    case MOD_DELAY:
        if (sig_ref(c, pstr(m, "input", NULL)) < 0) FAIL("%s: choose the input signal", n);
        break;
    case MOD_PUMP: return pump_mod_check(c, m);
    case MOD_INVERTER: return inv_mod_check(c, m);
    case MOD_DRV: {
        if (!m->drv) FAIL("unknown module type");
        const char *e = m->drv->check ? m->drv->check(c, m) : NULL;
        if (e) FAIL("%s: %s", n, e);
        break;
    }
    default: FAIL("unknown module type");
    }
    return NULL;
}

int mod_owned_gpios(const mod_cfg_t *m, int *out, int max)
{
    if (m->type == MOD_PUMP) return pump_mod_gpios(m, out, max);
    if (m->type == MOD_DRV && m->drv && m->drv->gpios) return m->drv->gpios(m, out, max);
    return 0;
}

/* ------------------------------------------------------------------ runtime */

typedef struct {
    /* channel */
    bool manual, override, sched_prev, requested, on, shed;
    /* shedding */
    int level;
    uint32_t below_low_ms, below_high_ms;
    /* button / delay / logic */
    bool last_in, out;
    uint32_t presses, since_ms;
    /* resolved references */
    int in_sig, target_sig, target_mod, shed_mod;
    int inputs[8], ninputs;
} rt_t;

/* channel timers survive a reboot / update (RTC memory) */
#define RTC_MAGIC 0x524D4F31u   /* "RMO1" */
typedef struct {
    uint32_t magic;
    struct { char id[16]; uint32_t left_ms; } t[MOD_MAX];
} rtc_timers_t;
static RTC_NOINIT_ATTR rtc_timers_t s_rtc;

static SemaphoreHandle_t s_lock;
static const cfg_t *s_cfg;
static rt_t s_rt[MOD_MAX];
/* drivers: their state and why they could not start */
static void *s_st[MOD_MAX];
EXT_RAM_BSS_ATTR static char s_derr[MOD_MAX][120];

/* ------------------------------------------------------------------ driver state in NVS
 * {"<module id>": {"t": "<type>", ...what the driver saved}}. Restored when a
 * module with the same id and type starts again (reboot, power cut, preset change). */
static cJSON *s_saved;         /* last saved / loaded */
static char *s_saved_txt;
static uint32_t s_saved_fast;  /* hash of the keys that do not start with "_" */
static int64_t s_fast_dirty_us, s_last_save_us;
static uint32_t s_state_ms;

static uint32_t fnv(uint32_t h, const char *s)
{
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h;
}

/* hash of the "fast" keys of every module (not "_..." ones) */
static uint32_t fast_hash(cJSON *all)
{
    uint32_t h = 2166136261u;
    cJSON *m, *k;
    cJSON_ArrayForEach(m, all) {
        h = fnv(h, m->string);
        cJSON_ArrayForEach(k, m) {
            if (k->string[0] == '_') continue;
            char *v = cJSON_PrintUnformatted(k);
            h = fnv(fnv(h, k->string), v ? v : "");
            free(v);
        }
    }
    return h;
}

static cJSON *state_collect(void)
{
    cJSON *all = cJSON_CreateObject();
    for (int i = 0; s_cfg && i < s_cfg->nmods; i++) {
        const mod_cfg_t *m = &s_cfg->mods[i];
        if (m->type != MOD_DRV || !s_st[i] || !m->drv->save) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "t", m->drv->type);
        m->drv->save(s_st[i], o);
        cJSON_AddItemToObject(all, m->id, o);
    }
    /* modules that are not running now keep their last state (a preset may bring them back) */
    cJSON *old;
    cJSON_ArrayForEach(old, s_saved) {
        if (!cJSON_GetObjectItem(all, old->string) && cJSON_GetArraySize(all) < 40)
            cJSON_AddItemToObject(all, old->string, cJSON_Duplicate(old, true));
    }
    return all;
}

static void state_write(cJSON *all, const char *txt)
{
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "rstate", txt, strlen(txt) + 1);
        nvs_commit(h);
        nvs_close(h);
    }
    cJSON_Delete(s_saved);
    s_saved = all;
    free(s_saved_txt);
    s_saved_txt = strdup(txt);
    s_saved_fast = fast_hash(all);
    s_last_save_us = esp_timer_get_time();
    s_fast_dirty_us = 0;
}

/* force: save now if anything changed (before a restart / preset change) */
static void state_check(bool force)
{
    cJSON *all = state_collect();
    char *txt = cJSON_PrintUnformatted(all);
    if (!txt || (s_saved_txt && !strcmp(txt, s_saved_txt))) { free(txt); cJSON_Delete(all); s_fast_dirty_us = 0; return; }
    int64_t now = esp_timer_get_time();
    bool fast = fast_hash(all) != s_saved_fast;
    if (fast && !s_fast_dirty_us) s_fast_dirty_us = now;
    if (force || (fast && now - s_fast_dirty_us >= 2000000) || now - s_last_save_us >= 120000000) {
        state_write(all, txt);
    } else {
        cJSON_Delete(all);
    }
    free(txt);
}

static void state_load(void)
{
    nvs_handle_t h;
    size_t len = 0;
    if (nvs_open("tor", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "rstate", NULL, &len) == ESP_OK && len > 1 && len < 16384) {
        char *txt = malloc(len);
        if (txt && nvs_get_blob(h, "rstate", txt, &len) == ESP_OK) {
            txt[len - 1] = 0;
            s_saved = cJSON_Parse(txt);
            s_saved_txt = txt;
            txt = NULL;
            if (s_saved) s_saved_fast = fast_hash(s_saved);
        }
        free(txt);
    }
    nvs_close(h);
}

static void state_restore(int i)
{
    const mod_cfg_t *m = &s_cfg->mods[i];
    cJSON *o = cJSON_GetObjectItem(s_saved, m->id);
    cJSON *t = cJSON_GetObjectItem(o, "t");
    if (s_st[i] && m->drv->restore && cJSON_IsString(t) && !strcmp(t->valuestring, m->drv->type)) m->drv->restore(s_st[i], o);
}

/* reboot / OTA: the last seconds of state go to NVS too */
static void state_on_shutdown(void)
{
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) == pdTRUE) {
        state_check(true);
        xSemaphoreGive(s_lock);
    }
}
static int64_t s_dirty_us;

static uint32_t *timer_of(int i)
{
    const char *id = s_cfg->mods[i].id;
    for (int k = 0; k < MOD_MAX; k++) if (!strcmp(s_rtc.t[k].id, id)) return &s_rtc.t[k].left_ms;
    for (int k = 0; k < MOD_MAX; k++) {
        if (!s_rtc.t[k].id[0]) {
            snprintf(s_rtc.t[k].id, sizeof(s_rtc.t[k].id), "%s", id);
            s_rtc.t[k].left_ms = 0;
            return &s_rtc.t[k].left_ms;
        }
    }
    return &s_rtc.t[0].left_ms;
}

typedef struct { char id[16]; uint8_t manual, override, sched_prev, pad; } chan_save_t;

static void load_channels(void)
{
    nvs_handle_t h;
    chan_save_t sv[MOD_MAX];
    size_t len = sizeof(sv);
    int n = 0;
    if (nvs_open("tor", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "rchan", sv, &len) == ESP_OK) n = (int)(len / sizeof(chan_save_t));
        nvs_close(h);
    }
    for (int i = 0; i < s_cfg->nmods; i++) {
        if (s_cfg->mods[i].type != MOD_CHANNEL) continue;
        const char *start = pstr(&s_cfg->mods[i], "start", "last");
        for (int k = 0; k < n; k++) {
            if (strncmp(sv[k].id, s_cfg->mods[i].id, sizeof(sv[k].id))) continue;
            s_rt[i].manual = sv[k].manual;
            s_rt[i].override = sv[k].override;
            s_rt[i].sched_prev = sv[k].sched_prev;
        }
        if (!strcmp(start, "on")) s_rt[i].manual = true;
        if (!strcmp(start, "off")) s_rt[i].manual = false;
    }
}

static void save_channels(void)
{
    chan_save_t sv[MOD_MAX];
    int n = 0;
    for (int i = 0; s_cfg && i < s_cfg->nmods; i++) {
        if (s_cfg->mods[i].type != MOD_CHANNEL) continue;
        memset(&sv[n], 0, sizeof(sv[n]));
        snprintf(sv[n].id, sizeof(sv[n].id), "%s", s_cfg->mods[i].id);
        sv[n].manual = s_rt[i].manual;
        sv[n].override = s_rt[i].override;
        sv[n].sched_prev = s_rt[i].sched_prev;
        n++;
    }
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "rchan", sv, (size_t)n * sizeof(chan_save_t));
    nvs_commit(h);
    nvs_close(h);
}

void mod_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    state_load();
    esp_register_shutdown_handler(state_on_shutdown);
    if (s_rtc.magic != RTC_MAGIC) {
        memset(&s_rtc, 0, sizeof(s_rtc));
        s_rtc.magic = RTC_MAGIC;
    }
    pump_mod_init();
    inv_mod_init();
}

void mod_pause(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    state_check(true);   /* the next preset restores what the modules had */
    for (int i = 0; s_cfg && i < s_cfg->nmods; i++) {   /* drivers let go of their hardware */
        const mod_cfg_t *m = &s_cfg->mods[i];
        if (m->type == MOD_DRV && m->drv && s_st[i] && m->drv->stop) m->drv->stop(s_st[i]);
        s_st[i] = NULL;
    }
    if (s_dirty_us) {
        s_dirty_us = 0;
        save_channels();
    }
}

void mod_apply(const cfg_t *c)
{
    s_cfg = c;
    memset(s_rt, 0, sizeof(s_rt));
    const mod_cfg_t *pump = NULL, *inv = NULL;
    for (int i = 0; i < c->nmods; i++) {
        const mod_cfg_t *m = &c->mods[i];
        rt_t *r = &s_rt[i];
        r->in_sig = sig_ref(c, pstr(m, m->type == MOD_SHEDDING ? "source" : "input", NULL));
        r->target_sig = sig_ref(c, pstr(m, "target", NULL));
        r->target_mod = mod_ref(c, pstr(m, "target", NULL), MOD_CHANNEL);
        r->shed_mod = mod_ref(c, pstr(m, "shed", NULL), MOD_SHEDDING);
        cJSON *in = cJSON_GetObjectItem(m->p, "inputs"), *it;
        cJSON_ArrayForEach(it, in) {
            if (r->ninputs < 8 && cJSON_IsString(it)) r->inputs[r->ninputs++] = sig_ref(c, it->valuestring);
        }
        if (m->type == MOD_PUMP) pump = m;
        if (m->type == MOD_INVERTER) inv = m;
    }
    /* clean up timers of channels that are gone */
    for (int k = 0; k < MOD_MAX; k++) {
        if (s_rtc.t[k].id[0] && mod_ref(c, s_rtc.t[k].id, MOD_CHANNEL) < 0) memset(&s_rtc.t[k], 0, sizeof(s_rtc.t[k]));
    }
    load_channels();
    pump_mod_apply(c, pump);
    inv_mod_apply(c, inv);
    for (int i = 0; i < c->nmods; i++) {
        const mod_cfg_t *m = &c->mods[i];
        s_st[i] = NULL;
        s_derr[i][0] = 0;
        if (m->type != MOD_DRV || !m->drv || !m->drv->start) continue;
        s_st[i] = m->drv->start(c, m, s_derr[i], sizeof(s_derr[i]));
        if (!s_st[i] && !s_derr[i][0]) snprintf(s_derr[i], sizeof(s_derr[i]), "не запустился");
        if (!s_st[i]) ESP_LOGW(TAG, "%s: %s", m->id, s_derr[i]);
        else state_restore(i);
    }
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------ logic */

static bool in_window(int on, int off, int now)
{
    return on <= off ? (now >= on && now < off) : (now >= on || now < off);
}

static void tick_channel(int i, uint32_t dt, int now_min)
{
    const mod_cfg_t *m = &s_cfg->mods[i];
    rt_t *r = &s_rt[i];
    uint32_t *left = timer_of(i);
    if (*left) *left = *left > dt ? *left - dt : 0;
    cJSON *sc = cJSON_GetObjectItem(m->p, "schedule");
    bool sched_on = cJSON_IsObject(sc) && cJSON_IsTrue(cJSON_GetObjectItem(sc, "enabled")) && now_min >= 0;
    bool sched = false;
    if (sched_on) {
        cJSON *on = cJSON_GetObjectItem(sc, "on"), *off = cJSON_GetObjectItem(sc, "off");
        sched = in_window(hhmm(on->valuestring), hhmm(off->valuestring), now_min);
        if (sched != r->sched_prev) {
            r->override = false;   /* a schedule edge ends a manual override */
            r->sched_prev = sched;
            s_dirty_us = esp_timer_get_time();
        }
    }
    if (*left) r->requested = true;
    else if (sched_on && !r->override) r->requested = sched;
    else r->requested = r->manual;
    int lvl = r->shed_mod >= 0 ? s_rt[r->shed_mod].level : 0;
    const char *pr = pstr(m, "priority", "low");
    r->shed = r->requested && ((!strcmp(pr, "low") && lvl >= 1) || (!strcmp(pr, "high") && lvl >= 2));
    r->on = r->requested && !r->shed;
}

static void tick_shed(int i, uint32_t dt)
{
    const mod_cfg_t *m = &s_cfg->mods[i];
    rt_t *r = &s_rt[i];
    if (r->in_sig < 0) return;
    float v = sig_value(r->in_sig);
    float lo = (float)pnum(m, "low", 0), hi = (float)pnum(m, "high", 0), hy = (float)pnum(m, "hyst", 0.5);
    uint32_t delay = (uint32_t)pnum(m, "delay_ms", 10000);
    r->below_low_ms = lo && v < lo ? r->below_low_ms + dt : 0;
    r->below_high_ms = hi && v < hi ? r->below_high_ms + dt : 0;
    int lvl = r->level;
    if (hi && r->below_high_ms >= delay) lvl = 2;
    else if (lo && r->below_low_ms >= delay && lvl < 1) lvl = 1;
    /* back up with hysteresis */
    if (lvl == 2 && (!hi || v > hi + hy)) lvl = lo && v < lo + hy ? 1 : 0;
    if (lvl == 1 && (!lo || v > lo + hy)) lvl = 0;
    if (lvl != r->level) ESP_LOGW(TAG, "%s: load shedding level %d (%.2f)", m->id, lvl, v);
    r->level = lvl;
}

static void button_action(int i)
{
    const mod_cfg_t *m = &s_cfg->mods[i];
    rt_t *r = &s_rt[i];
    const char *a = pstr(m, "action", "toggle");
    if (!strcmp(a, "all_off")) {
        for (int k = 0; k < s_cfg->nmods; k++) {
            if (s_cfg->mods[k].type == MOD_CHANNEL) {
                s_rt[k].manual = false;
                *timer_of(k) = 0;
            }
        }
    } else if (r->target_mod >= 0) {
        rt_t *t = &s_rt[r->target_mod];
        uint32_t *left = timer_of(r->target_mod);
        bool want = !strcmp(a, "on") ? true : !strcmp(a, "off") ? false : !t->requested;
        if (!strcmp(a, "timer")) {
            if (*left) *left = 0;
            else { *left = (uint32_t)(pnum(m, "minutes", 30) * 60000); t->manual = false; }
        } else {
            t->manual = want;
            *left = 0;
            t->override = true;
        }
    } else if (r->target_sig >= 0) {
        bool want = !strcmp(a, "on") ? true : !strcmp(a, "off") ? false : !sig_on(r->target_sig);
        sig_post(r->target_sig, want);   /* never sig_set here: deadlock with a preset change */
    }
    s_dirty_us = esp_timer_get_time();
    ESP_LOGI(TAG, "%s: %s", m->id, a);
}

void mod_tick(uint32_t dt)
{
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) return;   /* being reconfigured */
    const cfg_t *c = s_cfg;
    if (c) {
        int now_min = -1;
        if (clock_valid()) {
            time_t t = time(NULL);
            struct tm tm;
            localtime_r(&t, &tm);
            now_min = tm.tm_hour * 60 + tm.tm_min;
        }
        /* shedding first: channels read its level */
        for (int i = 0; i < c->nmods; i++) if (c->mods[i].type == MOD_SHEDDING) tick_shed(i, dt);
        for (int i = 0; i < c->nmods; i++) {
            rt_t *r = &s_rt[i];
            const mod_cfg_t *m = &c->mods[i];
            switch (m->type) {
            case MOD_CHANNEL: tick_channel(i, dt, now_min); break;
            case MOD_BUTTON: {
                bool in = r->in_sig >= 0 && sig_on(r->in_sig);
                if (in && !r->last_in) { r->presses++; button_action(i); }
                r->last_in = in;
                r->out = in;
                break;
            }
            case MOD_LOGIC: {
                const char *op = pstr(m, "op", "and");
                int n_on = 0;
                for (int k = 0; k < r->ninputs; k++) n_on += r->inputs[k] >= 0 && sig_on(r->inputs[k]);
                bool all = n_on == r->ninputs, any = n_on > 0;
                r->out = !strcmp(op, "and") ? all : !strcmp(op, "or") ? any : !strcmp(op, "xor") ? (n_on & 1)
                       : !strcmp(op, "nand") ? !all : !strcmp(op, "nor") ? !any : !any;   /* not = nor */
                break;
            }
            case MOD_DELAY: {
                bool in = r->in_sig >= 0 && sig_on(r->in_sig);
                if (in != r->out) {
                    r->since_ms += dt;
                    if (r->since_ms >= (uint32_t)pnum(m, in ? "on_ms" : "off_ms", 0)) { r->out = in; r->since_ms = 0; }
                } else {
                    r->since_ms = 0;
                }
                break;
            }
            case MOD_DRV:
                if (s_st[i] && m->drv->tick) m->drv->tick(s_st[i], dt);
                break;
            default: break;
            }
        }
        pump_mod_tick(dt);
        inv_mod_tick(dt);
        if ((s_state_ms += dt) >= 1000) {
            s_state_ms = 0;
            state_check(false);
        }
        if (s_dirty_us && esp_timer_get_time() - s_dirty_us > 3000000) {
            s_dirty_us = 0;
            save_channels();
        }
    }
    xSemaphoreGive(s_lock);
}

/* cfg.c changed the parameters of module i (same id and type): only this
 * module restarts, with its state; everything else keeps running */
void mod_replace(int i, cJSON *params)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    mod_cfg_t *m = (mod_cfg_t *)&s_cfg->mods[i];
    state_check(true);
    if (m->type == MOD_DRV && m->drv && s_st[i] && m->drv->stop) m->drv->stop(s_st[i]);
    s_st[i] = NULL;
    cJSON_Delete(m->p);
    m->p = params;
    jstr_name(m);
    if (m->type == MOD_DRV && m->drv && m->drv->start) {
        s_derr[i][0] = 0;
        s_st[i] = m->drv->start(s_cfg, m, s_derr[i], sizeof(s_derr[i]));
        if (!s_st[i] && !s_derr[i][0]) snprintf(s_derr[i], sizeof(s_derr[i]), "не запустился");
        if (s_st[i]) state_restore(i);
    }
    /* built-in types read their parameters every tick: nothing else to do */
    ESP_LOGI(TAG, "%s: settings changed (only this module restarted)", m->id);
    xSemaphoreGive(s_lock);
}

float mod_out(int i, int out)
{
    const cfg_t *c = s_cfg;
    if (!c || i < 0 || i >= c->nmods) return 0;
    const rt_t *r = &s_rt[i];
    switch (c->mods[i].type) {
    case MOD_CHANNEL:
        switch (out) {
        case 0: return r->on;
        case 1: return r->requested;
        case 2: return r->manual;
        case 3: return r->shed;
        case 4: return (float)(s_rtc.magic == RTC_MAGIC ? *timer_of(i) / 1000 : 0);
        }
        return 0;
    case MOD_SHEDDING:
        switch (out) {
        case 0: return (float)r->level;
        case 1: return r->level >= 1;
        case 2: return r->level >= 2;
        case 3: return r->in_sig >= 0 ? sig_value(r->in_sig) : 0;
        }
        return 0;
    case MOD_BUTTON: return out == 0 ? r->out : (float)r->presses;
    case MOD_LOGIC:
    case MOD_DELAY: return r->out;
    case MOD_PUMP: return pump_mod_out(out);
    case MOD_INVERTER: return inv_mod_out(out);
    case MOD_DRV: return s_st[i] && c->mods[i].drv->out ? c->mods[i].drv->out(s_st[i], out) : 0;
    default: return 0;
    }
}

/* ------------------------------------------------------------------ commands */

const char *mod_cmd(const char *id, const char *action, cJSON *args, cJSON **reply)
{
    const char *err = NULL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = s_cfg ? mod_ref(s_cfg, id, MOD_TYPES) : -1;
    if (i < 0) {
        err = "no such module";
    } else {
        const mod_cfg_t *m = &s_cfg->mods[i];
        rt_t *r = &s_rt[i];
        switch (m->type) {
        case MOD_CHANNEL: {
            uint32_t *left = timer_of(i);
            cJSON *sch = cJSON_GetObjectItem(m->p, "schedule");
            bool sched = cJSON_IsObject(sch) && cJSON_IsTrue(cJSON_GetObjectItem(sch, "enabled"));
            if (!strcmp(action, "on") || !strcmp(action, "off") || !strcmp(action, "toggle")) {
                r->manual = !strcmp(action, "on") ? true : !strcmp(action, "off") ? false : !r->requested;
                *left = 0;
                if (sched) r->override = true;
            } else if (!strcmp(action, "timer")) {
                cJSON *s = cJSON_GetObjectItem(args, "seconds");
                double sec = cJSON_IsNumber(s) ? s->valuedouble : 0;
                if (sec < 0 || sec > 7 * 86400) { err = "seconds: 0 .. 7 days"; break; }
                *left = (uint32_t)(sec * 1000);
                if (sec > 0) {
                    r->manual = false;   /* "on for N, then off" */
                    if (sched) r->override = true;
                }
            } else {
                err = "channel: on / off / toggle / timer {seconds}";
            }
            break;
        }
        case MOD_PUMP: err = pump_mod_cmd(action, args); break;
        case MOD_INVERTER: err = inv_mod_cmd(action, args); break;
        case MOD_BUTTON:
            if (!strcmp(action, "press")) button_action(i);
            else err = "button: press";
            break;
        case MOD_DRV:
            if (!s_st[i]) err = s_derr[i][0] ? s_derr[i] : "module is not running";
            else if (!m->drv->cmd) err = "this module has no actions";
            else err = m->drv->cmd(s_st[i], action, args, reply);
            break;
        default: err = "this module has no actions";
        }
        if (!err) s_dirty_us = esp_timer_get_time();
    }
    xSemaphoreGive(s_lock);
    return err;
}

cJSON *mod_status_json(void)
{
    cJSON *a = cJSON_CreateArray();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; s_cfg && i < s_cfg->nmods; i++) {
        const mod_cfg_t *m = &s_cfg->mods[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", m->id);
        cJSON_AddStringToObject(o, "type", mod_type_name(m));
        cJSON_AddStringToObject(o, "name", m->name);
        cJSON_AddStringToObject(o, "icon", m->icon);
        cJSON *outs = cJSON_AddObjectToObject(o, "outs");
        for (int k = 0; k < MOD_MAX_OUTS; k++) {
            const char *n = out_name(m, k);
            if (!n) break;
            float v = mod_out(i, k);
            if (mod_out_is_value(m, k)) cJSON_AddNumberToObject(outs, n, round((double)v * 100) / 100);
            else cJSON_AddBoolToObject(outs, n, v != 0);
        }
        if (m->type == MOD_PUMP) cJSON_AddItemToObject(o, "info", pump_mod_info_json());
        if (m->type == MOD_INVERTER) cJSON_AddItemToObject(o, "info", inv_mod_info_json());
        if (m->type == MOD_DRV) {
            if (s_derr[i][0]) cJSON_AddStringToObject(o, "error", s_derr[i]);
            if (s_st[i] && m->drv->info) {
                cJSON *inf = cJSON_AddObjectToObject(o, "info");
                m->drv->info(s_st[i], inf);
            }
        }
        cJSON_AddItemToArray(a, o);
    }
    xSemaphoreGive(s_lock);
    return a;
}
