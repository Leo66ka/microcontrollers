/*
 * Boards talking to each other: the "remote" module reads a signal of another
 * board (or drives a manual signal there).
 *
 * Two ways, whichever answers:
 *  - same network: the other board is found over mDNS (tor-xxxxxx.local) and
 *    asked over HTTP once a second (sig_get / set_signal), no internet needed;
 *  - through the broker (cloud.c), anywhere:
 *      tor/<peer>/want/<me>   retained ["sig1","sig2"]   what I need from <peer>
 *      tor/<peer>/sig         retained {"sig1":[v,on],..} <peer> publishes what is wanted
 *      tor/<peer>/req         set_signal for writes
 *    A board publishes only the signals someone asked for, only on change
 *    (and once a minute), so the broker's free traffic is not wasted.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "mbedtls/base64.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip4_addr.h"
#include "sdkconfig.h"
#include "mdns.h"
#include "cfg.h"
#include "cloud.h"
#include "mod_drv.h"
#include "settings.h"
#include "sig.h"
#include "link.h"
#include "mod_impl.h"


#if CONFIG_SPIRAM
/* with PSRAM: room for every reading of an inverter on another board (~30) */
#define LINKS 48
#define POLL_BODY 1024
#define POLL_REPLY 2048
#else
/* no PSRAM: internal RAM is short */
#define LINKS 16
#define POLL_BODY 256
#define POLL_REPLY 1024   /* room for a raw inverter packet text (base64, ~800) */
#endif
#define PKT_CAP 800         /* packet text a link keeps ("seq:base64,..." of up to 4 frames) */
#define WANTS 8

typedef struct {
    bool used, write;
    char peer[16], sig[16];
    float v;
    bool on;
    int64_t at_us;          /* last fresh value (read) / last sent (write) */
    bool local;             /* the last value came over the LAN */
    bool dirty;             /* write: send v */
    char err[64];
    /* packet link (inverter "remote"): the other board's raw frames, "<seq>:<base64>" */
    bool pkt;
    uint32_t pseq;          /* bumps when the text changes */
    char *pbuf;             /* PKT_CAP, allocated while the link is open */
} link_t;

typedef struct {
    char id[16];
    uint32_t ip;            /* 0 = unknown */
    int64_t resolved_us, next_try_us;
    int fails;
} peer_t;

typedef struct { char from[16]; char ids[8][16]; int n; } want_t;

/* only tasks touch these (never while flash is written): PSRAM */
EXT_RAM_BSS_ATTR static link_t s_l[LINKS];
EXT_RAM_BSS_ATTR static peer_t s_p[LINKS];
EXT_RAM_BSS_ATTR static want_t s_w[WANTS];
static SemaphoreHandle_t s_lock;
static bool s_started;
static uint32_t s_shared_hash;   /* FNV-1a of the last published text */
static int64_t s_shared_at;

/* the other board's packet text (lock held) */
static void take_packet(link_t *l, const char *txt)
{
    if (!l->pkt || !l->pbuf || !txt || strlen(txt) >= PKT_CAP || !strcmp(l->pbuf, txt)) return;
    strcpy(l->pbuf, txt);
    l->pseq++;
}

static uint32_t fnv(const char *t)
{
    uint32_t h = 2166136261u;
    for (; t && *t; t++) h = (h ^ (uint8_t)*t) * 16777619u;
    return h;
}

/* ------------------------------------------------------------------ messages from the broker */

static void on_msg(const char *topic, const char *payload)
{
    char me_want[48];
    snprintf(me_want, sizeof(me_want), "tor/%s/want/", device_id());
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!strncmp(topic, me_want, strlen(me_want))) {   /* somebody wants some of my signals */
        const char *from = topic + strlen(me_want);
        int k = -1, free_k = -1;
        for (int i = 0; i < WANTS; i++) {
            if (!strcmp(s_w[i].from, from)) k = i;
            if (!s_w[i].from[0] && free_k < 0) free_k = i;
        }
        if (k < 0) k = free_k;
        if (k >= 0) {
            cJSON *a = cJSON_Parse(payload), *it;
            memset(&s_w[k], 0, sizeof(s_w[k]));
            if (cJSON_IsArray(a) && cJSON_GetArraySize(a) > 0) {
                snprintf(s_w[k].from, sizeof(s_w[k].from), "%s", from);
                cJSON_ArrayForEach(it, a) {
                    if (s_w[k].n < 8 && cJSON_IsString(it)) snprintf(s_w[k].ids[s_w[k].n++], 16, "%s", it->valuestring);
                }
            }
            cJSON_Delete(a);
            s_shared_at = 0;   /* publish right away */
        }
    } else {   /* tor/<peer>/sig */
        char peer[16] = "";
        if (sscanf(topic, "tor/%15[^/]/sig", peer) == 1) {
            cJSON *o = cJSON_Parse(payload);
            for (int i = 0; o && i < LINKS; i++) {
                link_t *l = &s_l[i];
                if (!l->used || l->write || l->pkt || strcmp(l->peer, peer)) continue;   /* packets: Wi-Fi only */
                cJSON *v = cJSON_GetObjectItem(o, l->sig);
                if (cJSON_IsArray(v) && cJSON_GetArraySize(v) >= 2) {
                    l->v = (float)cJSON_GetArrayItem(v, 0)->valuedouble;
                    l->on = cJSON_IsTrue(cJSON_GetArrayItem(v, 1));
                    l->at_us = esp_timer_get_time();
                    l->local = false;
                    l->err[0] = 0;
                }
            }
            cJSON_Delete(o);
        }
    }
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------ LAN */

typedef struct { char *buf; int len, cap; } resp_t;

static esp_err_t on_http(esp_http_client_event_t *e)
{
    resp_t *r = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && r && r->len + e->data_len < r->cap) {
        memcpy(r->buf + r->len, e->data, (size_t)e->data_len);
        r->len += e->data_len;
        r->buf[r->len] = 0;
    }
    return ESP_OK;
}

/* POST {...} to http://ip/api; reply text into out (NUL-terminated) */
static bool api_call(uint32_t ip, const char *body, char *out, int cap)
{
    char url[40];
    esp_ip4_addr_t a = {.addr = ip};
    snprintf(url, sizeof(url), "http://" IPSTR "/api", IP2STR(&a));
    resp_t r = {out, 0, cap};
    out[0] = 0;
    esp_http_client_config_t c = {.url = url, .method = HTTP_METHOD_POST, .timeout_ms = 1500, .event_handler = on_http,
                                  .user_data = &r, .buffer_size = 1024, .buffer_size_tx = 512};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return false;
    esp_http_client_set_header(h, "Content-Type", "application/json");
    esp_http_client_set_post_field(h, body, (int)strlen(body));
    esp_err_t e = esp_http_client_perform(h);
    int st = esp_http_client_get_status_code(h);
    esp_http_client_cleanup(h);
    return e == ESP_OK && st == 200 && r.len > 0;
}

static peer_t *peer_of(const char *id)
{
    for (int i = 0; i < LINKS; i++) if (s_p[i].id[0] && !strcmp(s_p[i].id, id)) return &s_p[i];
    for (int i = 0; i < LINKS; i++) {
        if (!s_p[i].id[0]) {
            memset(&s_p[i], 0, sizeof(s_p[i]));
            snprintf(s_p[i].id, sizeof(s_p[i].id), "%s", id);
            return &s_p[i];
        }
    }
    return NULL;
}

static void resolve(peer_t *p)
{
    int64_t now = esp_timer_get_time();
    if (p->ip && now - p->resolved_us < 300 * 1000000LL) return;
    if (now < p->next_try_us) return;
    esp_ip4_addr_t a = {0};
    if (mdns_query_a(p->id, 1500, &a) == ESP_OK && a.addr) {
        p->ip = a.addr;
        p->resolved_us = now;
        p->fails = 0;
    } else {
        p->ip = 0;
        p->next_try_us = now + 30 * 1000000LL;   /* not on this network: ask again later */
    }
}

/* ------------------------------------------------------------------ the task */

static void publish_wants(int64_t now, bool force)
{
    static uint32_t last[LINKS];   /* hash of the last list sent (0 = none) */
    static int64_t last_at;
    bool every_minute = now - last_at > 60 * 1000000LL;
    if (every_minute) last_at = now;
    for (int i = 0; i < LINKS; i++) {
        if (!s_p[i].id[0]) continue;
        cJSON *a = cJSON_CreateArray();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int k = 0; k < LINKS; k++) {
            /* packet links: same Wi-Fi only for now, never asked through the broker */
            if (s_l[k].used && !s_l[k].write && !s_l[k].pkt && !strcmp(s_l[k].peer, s_p[i].id)) cJSON_AddItemToArray(a, cJSON_CreateString(s_l[k].sig));
        }
        xSemaphoreGive(s_lock);
        char *txt = cJSON_PrintUnformatted(a);
        cJSON_Delete(a);
        uint32_t h = fnv(txt);
        if (txt && (force || every_minute || h != last[i])) {
            char topic[64];
            snprintf(topic, sizeof(topic), "tor/%s/want/%s", s_p[i].id, device_id());
            if (cloud_publish(topic, txt, true)) last[i] = h;
            snprintf(topic, sizeof(topic), "tor/%s/sig", s_p[i].id);
            if (strcmp(txt, "[]")) cloud_subscribe(topic);
        }
        free(txt);
    }
}

/* my signals somebody asked for */
static void publish_shared(int64_t now)
{
    const cfg_t *c = cfg_get();
    cJSON *o = cJSON_CreateObject();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int w = 0; c && w < WANTS; w++) {
        for (int k = 0; k < s_w[w].n; k++) {
            int i = cfg_signal_index(s_w[w].ids[k]);
            if (i < 0 || cJSON_GetObjectItem(o, s_w[w].ids[k])) continue;
            cJSON *v = cJSON_CreateArray();
            cJSON_AddItemToArray(v, cJSON_CreateNumber(round((double)sig_value(i) * 100) / 100));
            cJSON_AddItemToArray(v, cJSON_CreateBool(sig_on(i)));
            cJSON_AddItemToObject(o, s_w[w].ids[k], v);
        }
    }
    xSemaphoreGive(s_lock);
    if (!cJSON_GetArraySize(o)) { cJSON_Delete(o); return; }
    char *txt = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    uint32_t h = fnv(txt);
    if (txt && (h != s_shared_hash || now - s_shared_at > 60 * 1000000LL)) {
        char topic[48];
        snprintf(topic, sizeof(topic), "tor/%s/sig", device_id());
        if (cloud_publish(topic, txt, true)) {
            s_shared_hash = h;
            s_shared_at = now;
        }
    }
    free(txt);
}

static void poll_peer(peer_t *p, int64_t now)
{
    /* only link_task polls: static, off its stack */
    EXT_RAM_BSS_ATTR static char body[POLL_BODY];
    int n = snprintf(body, sizeof(body), "{\"cmd\":\"sig_get\",\"ids\":[");
    bool any = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 0; k < LINKS && n < (int)sizeof(body) - 24; k++) {
        if (s_l[k].used && !s_l[k].write && !strcmp(s_l[k].peer, p->id)) {
            n += snprintf(body + n, sizeof(body) - (size_t)n, "%s\"%s\"", any ? "," : "", s_l[k].sig);
            any = true;
        }
    }
    xSemaphoreGive(s_lock);
    if (!any) return;
    snprintf(body + n, sizeof(body) - (size_t)n, "]}");
    resolve(p);
    if (!p->ip) return;
    EXT_RAM_BSS_ATTR static char out[POLL_REPLY];
    if (!api_call(p->ip, body, out, sizeof(out))) {
        if (++p->fails >= 3) { p->ip = 0; p->next_try_us = now + 10 * 1000000LL; }
        return;
    }
    p->fails = 0;
    cJSON *r = cJSON_Parse(out), *d = cJSON_GetObjectItem(r, "data");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 0; d && k < LINKS; k++) {
        link_t *l = &s_l[k];
        if (!l->used || l->write || strcmp(l->peer, p->id)) continue;
        cJSON *v = cJSON_GetObjectItem(d, l->sig);
        if (cJSON_IsObject(v)) {
            l->v = (float)cJSON_GetObjectItem(v, "v")->valuedouble;
            l->on = cJSON_IsTrue(cJSON_GetObjectItem(v, "on"));
            cJSON *pk = cJSON_GetObjectItem(v, "pkt");
            if (cJSON_IsString(pk)) take_packet(l, pk->valuestring);
            l->at_us = now;
            l->local = true;
            l->err[0] = 0;
        } else {
            char sig[16];
            snprintf(sig, sizeof(sig), "%s", l->sig);
            snprintf(l->err, sizeof(l->err), "на %s нет сигнала «%s»", p->id, sig);
        }
    }
    xSemaphoreGive(s_lock);
    cJSON_Delete(r);
}

static void send_write(link_t *l, int64_t now)
{
    char body[128];
    snprintf(body, sizeof(body), "{\"id\":\"link\",\"cmd\":\"set_signal\",\"sig\":\"%s\",\"value\":%g}", l->sig, (double)l->v);
    peer_t *p = peer_of(l->peer);
    bool done = false;
    if (p) {
        resolve(p);
        char out[256];
        if (p->ip && api_call(p->ip, body, out, sizeof(out))) {
            done = true;
            l->local = true;
            cJSON *r = cJSON_Parse(out);
            cJSON *ok = cJSON_GetObjectItem(r, "ok"), *er = cJSON_GetObjectItem(r, "error");
            if (cJSON_IsFalse(ok) && cJSON_IsString(er)) snprintf(l->err, sizeof(l->err), "%s", er->valuestring);
            else l->err[0] = 0;
            cJSON_Delete(r);
        }
    }
    if (!done && cloud_connected()) {
        char topic[48];
        snprintf(topic, sizeof(topic), "tor/%s/req", l->peer);
        done = cloud_publish(topic, body, false);
        l->local = false;
        if (done) l->err[0] = 0;
    }
    if (!done) {
        char peer[16];
        snprintf(peer, sizeof(peer), "%s", l->peer);
        snprintf(l->err, sizeof(l->err), "плата %s недоступна", peer);
    }
    else l->at_us = now;
    l->dirty = !done;
}

static void link_task(void *arg)
{
    char me_want[48];
    snprintf(me_want, sizeof(me_want), "tor/%s/want/+", device_id());
    cloud_subscribe(me_want);
    cloud_on_message(on_msg);
    bool was = false;
    int64_t last_poll = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        int64_t now = esp_timer_get_time();
        bool cl = cloud_connected();
        if (cl) {
            publish_wants(now, !was);
            publish_shared(now);
        }
        was = cl;
        /* writes waiting (and every 10 s again, a board may have rebooted) */
        for (int k = 0; k < LINKS; k++) {
            link_t *l = &s_l[k];
            if (l->used && l->write && (l->dirty || now - l->at_us > 10 * 1000000LL)) send_write(l, now);
        }
        if (now - last_poll < 1000000) continue;
        last_poll = now;
        for (int i = 0; i < LINKS; i++) if (s_p[i].id[0]) poll_peer(&s_p[i], now);
    }
}

static void link_start(void)
{
    if (s_started) return;
    s_started = true;
    /* never writes flash: the stack can live in PSRAM */
    if (xTaskCreateWithCaps(link_task, "link", 6144, NULL, 2, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        xTaskCreate(link_task, "link", 4096, NULL, 2, NULL);
    }
}

/* the stored preset starts its "remote" modules (cfg_init) before link_init:
 * whoever comes first creates the lock (both run in app_main) */
static void lock_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

void link_init(void)
{
    lock_init();
    link_start();   /* also serves other boards that want my signals */
}

/* ================================================================== "remote" module */

typedef struct {
    int slot, in;
    bool write;
    float last;
} rem_t;

static const drv_out_t REM_OUTS[] = {{"value", 1}, {"on", 0}, {"online", 0}, {"age_s", 1}, {NULL, 0}};

static const char *rem_check(const cfg_t *c, const mod_cfg_t *m)
{
    const char *b = drv_str(m, "board", ""), *sg = drv_str(m, "signal", "");
    if (strncmp(b, "tor-", 4) || strlen(b) > 15) return "choose the other board (tor-xxxxxx)";
    if (!strcmp(b, device_id())) return "this is the same board";
    if (!sg[0] || strlen(sg) > 15) return "signal id on that board";
    if (!strcmp(drv_str(m, "mode", "read"), "write") && drv_signal(c, m, "input") < 0) return "write: choose the local signal to send";
    return NULL;
}

static void *rem_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    rem_t *s = drv_alloc(sizeof(rem_t));
    if (!s) DRV_ERR("no memory");
    s->write = !strcmp(drv_str(m, "mode", "read"), "write");
    s->in = drv_signal(c, m, "input");
    s->last = NAN;
    lock_init();
    if (!s_lock) { free(s); DRV_ERR("no memory"); }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s->slot = -1;
    for (int i = 0; i < LINKS; i++) {
        if (!s_l[i].used) {
            memset(&s_l[i], 0, sizeof(s_l[i]));
            s_l[i].used = true;
            s_l[i].write = s->write;
            snprintf(s_l[i].peer, sizeof(s_l[i].peer), "%s", drv_str(m, "board", ""));
            snprintf(s_l[i].sig, sizeof(s_l[i].sig), "%s", drv_str(m, "signal", ""));
            peer_of(s_l[i].peer);
            s->slot = i;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (s->slot < 0) { free(s); DRV_ERR("too many links (%d)", LINKS); }
    return s;
}

static void rem_stop(void *st)
{
    rem_t *s = st;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_l[s->slot].used = false;
    xSemaphoreGive(s_lock);
    free(s);
}

static void rem_tick(void *st, uint32_t dt)
{
    rem_t *s = st;
    if (!s->write || s->in < 0) return;
    float v = sig_value(s->in);
    if (v != s->last) {
        s->last = v;
        link_t *l = &s_l[s->slot];
        l->v = v;
        l->dirty = true;
    }
}

static float rem_out(void *st, int i)
{
    rem_t *s = st;
    link_t *l = &s_l[s->slot];
    int64_t age = l->at_us ? (esp_timer_get_time() - l->at_us) / 1000000 : -1;
    bool online = age >= 0 && age < (s->write ? 30 : 15) && !l->err[0];
    switch (i) {
    case 0: return l->v;
    case 1: return l->on;
    case 2: return online;
    default: return (float)age;
    }
}

static void rem_info(void *st, cJSON *o)
{
    rem_t *s = st;
    link_t *l = &s_l[s->slot];
    cJSON_AddStringToObject(o, "via", !l->at_us ? "—" : l->local ? "Wi-Fi" : "облако");
    if (l->err[0]) cJSON_AddStringToObject(o, "error", l->err);
    else if (!l->at_us) cJSON_AddStringToObject(o, "error", cloud_connected() ? "жду данных от другой платы" : "другая плата не найдена в этой сети, облако не подключено");
}

const mod_drv_t DRV_REMOTE = {.type = "remote", .outs = REM_OUTS, .check = rem_check, .start = rem_start, .stop = rem_stop, .tick = rem_tick, .out = rem_out, .info = rem_info};

/* ================================================================== packet links (inverter "remote") */

int link_packet_open(const char *peer, const char *sig)
{
    lock_init();
    if (!s_lock || strncmp(peer, "tor-", 4) || strlen(peer) > 15) return -1;
    char *buf = heap_caps_calloc(1, PKT_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = calloc(1, PKT_CAP);
    if (!buf) return -1;
    int slot = -1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < LINKS; i++) {
        if (!s_l[i].used) {
            memset(&s_l[i], 0, sizeof(s_l[i]));
            s_l[i].used = true;
            s_l[i].pkt = true;
            s_l[i].pbuf = buf;
            snprintf(s_l[i].peer, sizeof(s_l[i].peer), "%s", peer);
            snprintf(s_l[i].sig, sizeof(s_l[i].sig), "%s", sig);
            peer_of(s_l[i].peer);
            slot = i;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (slot < 0) free(buf);
    return slot;
}

void link_packet_close(int slot)
{
    if (slot < 0 || slot >= LINKS) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    char *b = s_l[slot].pbuf;
    s_l[slot].pbuf = NULL;
    s_l[slot].pkt = false;
    s_l[slot].used = false;
    xSemaphoreGive(s_lock);
    free(b);
}

bool link_packet_get(int slot, uint32_t *seq, char *txt, size_t cap)
{
    if (slot < 0 || slot >= LINKS) return false;
    bool got = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    link_t *l = &s_l[slot];
    if (l->pkt && l->pseq && l->pseq != *seq && strlen(l->pbuf) < cap) {
        strcpy(txt, l->pbuf);
        *seq = l->pseq;
        got = true;
    }
    xSemaphoreGive(s_lock);
    return got;
}

void link_packet_state(int slot, bool *online, int *age_s, bool *local, char *err, size_t errlen)
{
    *online = false;
    *age_s = -1;
    *local = false;
    err[0] = 0;
    if (slot < 0 || slot >= LINKS) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    link_t *l = &s_l[slot];
    int64_t age = l->at_us ? (esp_timer_get_time() - l->at_us) / 1000000 : -1;
    *age_s = (int)age;
    *online = age >= 0 && age < 15 && !l->err[0];

    *local = l->local;
    if (l->err[0]) snprintf(err, errlen, "%s", l->err);
    else if (!l->at_us) snprintf(err, errlen, "%s", "другая плата не найдена в этой сети Wi-Fi (пакеты передаются только в одной сети)");
    else if (age >= 15) snprintf(err, errlen, "нет ответа по Wi-Fi %d с", (int)age);
    else if (!l->pseq) snprintf(err, errlen, "на той плате сигнал не из выхода «пакет» инвертора");
    xSemaphoreGive(s_lock);
}
