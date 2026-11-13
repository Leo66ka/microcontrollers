/*
 * Remote access through an MQTT broker (see cloud.h).
 *
 * A tiny MQTT 3.1.1 client (QoS 0 only) on top of esp-tls. It runs in its own
 * task whose stack lives in PSRAM (internal RAM on the S2 is short). That task
 * never touches flash; commands run in the HTTP server's task, the same place
 * as commands sent over Wi-Fi, and their replies come back through a queue.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "api.h"
#include "cloud.h"
#include "net.h"
#include "settings.h"

static const char *TAG = "cloud";

#define KEEPALIVE_S   60
#define PING_EVERY_S  30
#define MAX_IN        (96 * 1024)   /* biggest request we accept (a preset is <= 64 KB) */

/* two brokers: [0] main, [1] backup (host "" = none). The board uses the main
 * one; when it cannot connect it goes to the backup, and after BACK_TRY_S on
 * the backup it tries the main one again. The app listens on both. */
typedef struct {
    char host[96];
    int  port;
    char user[96];      /* flespi: the 64-character token is the user name */
    char pass[80];
} broker_t;
static broker_t s_br[2];
static int s_cur;                       /* broker in use */
#define s_host (s_br[s_cur].host)
#define s_port (s_br[s_cur].port)
#define s_user (s_br[s_cur].user)
#define s_pass (s_br[s_cur].pass)
#define BACK_TRY_S (30 * 60)
static volatile bool s_changed = true;

/* state for the app */
static volatile bool s_connected;
static char s_err[160];
static int64_t s_since_us;
static uint32_t s_rx, s_tx;

static QueueHandle_t s_replies;   /* char * from the HTTP task, freed after sending */

/* publications and subscriptions asked for by other parts (link.c) */
typedef struct { char *topic, *payload; bool retain; } out_msg_t;
static QueueHandle_t s_outq;
#define SUBS_MAX 12
EXT_RAM_BSS_ATTR static char s_subs[SUBS_MAX][64];
static int s_nsubs;
static volatile bool s_subs_dirty;
static SemaphoreHandle_t s_subs_lock;
static cloud_msg_cb_t s_on_msg;
static uint16_t s_pkt_id = 2;
static esp_tls_t *s_tls;
static char s_topic_req[48], s_topic_res[48], s_topic_status[48];
static char s_last_name[32];

/* ------------------------------------------------------------------ settings */

/* NVS keys: main "mqhost" ..., backup "mqhost2" ... */
static const char *const K_HOST[2] = {"mqhost", "mqhost2"}, *const K_PORT[2] = {"mqport", "mqport2"};
static const char *const K_USER[2] = {"mquser", "mquser2"}, *const K_PASS[2] = {"mqpass", "mqpass2"};

static void load(void)
{
    nvs_handle_t h;
    memset(s_br, 0, sizeof(s_br));
    s_br[0].port = s_br[1].port = 8883;
    s_cur = 0;
    if (nvs_open("tor", NVS_READONLY, &h) != ESP_OK) return;
    for (int i = 0; i < 2; i++) {
        broker_t *b = &s_br[i];
        size_t n = sizeof(b->host);
        if (nvs_get_str(h, K_HOST[i], b->host, &n) != ESP_OK) b->host[0] = 0;
        n = sizeof(b->user);
        if (nvs_get_str(h, K_USER[i], b->user, &n) != ESP_OK) b->user[0] = 0;
        n = sizeof(b->pass);
        if (nvs_get_str(h, K_PASS[i], b->pass, &n) != ESP_OK) b->pass[0] = 0;
        int32_t p;
        if (nvs_get_i32(h, K_PORT[i], &p) == ESP_OK && p > 0 && p < 65536) b->port = p;
    }
    nvs_close(h);
}

static const char *set_broker(int i, const char *host, int port, const char *user, const char *pass)
{
    if (strlen(host) >= sizeof(s_br[0].host)) return "host too long";
    if (user && strlen(user) >= sizeof(s_br[0].user)) return "user too long";
    if (pass && strlen(pass) >= sizeof(s_br[0].pass)) return "password too long";
    if (port <= 0 || port > 65535) port = 8883;
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) return "nvs";
    if (host[0]) {
        nvs_set_str(h, K_HOST[i], host);
        nvs_set_i32(h, K_PORT[i], port);
        nvs_set_str(h, K_USER[i], user ? user : "");
        if (pass) nvs_set_str(h, K_PASS[i], pass);
    } else {
        nvs_erase_key(h, K_HOST[i]);
        nvs_erase_key(h, K_USER[i]);
        nvs_erase_key(h, K_PASS[i]);
        nvs_erase_key(h, K_PORT[i]);
    }
    nvs_commit(h);
    nvs_close(h);
    load();
    s_changed = true;
    settings_touch();
    return NULL;
}

const char *cloud_set(const char *host, int port, const char *user, const char *pass)
{
    return set_broker(0, host, port, user, pass);
}

const char *cloud_set_backup(const char *host, int port, const char *user, const char *pass)
{
    return set_broker(1, host, port, user, pass);
}

cJSON *cloud_status_json(void)
{
    cJSON *o = cJSON_CreateObject();
    /* the main broker's settings (the app compares them with its own) */
    cJSON_AddBoolToObject(o, "enabled", s_br[0].host[0] != 0);
    cJSON_AddStringToObject(o, "host", s_br[0].host);
    cJSON_AddNumberToObject(o, "port", s_br[0].port);
    cJSON_AddStringToObject(o, "user", s_br[0].user);
    cJSON_AddBoolToObject(o, "has_pass", s_br[0].pass[0] != 0);
    cJSON *b = cJSON_AddObjectToObject(o, "backup");
    cJSON_AddStringToObject(b, "host", s_br[1].host);
    cJSON_AddNumberToObject(b, "port", s_br[1].port);
    cJSON_AddStringToObject(b, "user", s_br[1].user);
    cJSON_AddBoolToObject(b, "has_pass", s_br[1].pass[0] != 0);
    cJSON_AddStringToObject(o, "active", s_cur ? "backup" : "main");
    cJSON_AddBoolToObject(o, "connected", s_connected);
    cJSON_AddStringToObject(o, "error", s_err);
    cJSON_AddNumberToObject(o, "since_s", s_connected ? (esp_timer_get_time() - s_since_us) / 1000000 : 0);
    cJSON_AddNumberToObject(o, "rx", s_rx);
    cJSON_AddNumberToObject(o, "tx", s_tx);
    return o;
}

/* ------------------------------------------------------------------ wire */

static bool send_all(const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len) {
        int w = esp_tls_conn_write(s_tls, p, len);
        if (w == ESP_TLS_ERR_SSL_WANT_READ || w == ESP_TLS_ERR_SSL_WANT_WRITE) continue;
        if (w <= 0) return false;
        p += w;
        len -= w;
    }
    return true;
}

static bool recv_all(void *data, size_t len)
{
    uint8_t *p = data;
    while (len) {
        int r = esp_tls_conn_read(s_tls, p, len);
        if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) continue;
        if (r <= 0) return false;
        p += r;
        len -= r;
    }
    return true;
}

/* fixed header: type byte + remaining length (varint) */
static size_t put_header(uint8_t *out, uint8_t type, size_t rem)
{
    size_t n = 0;
    out[n++] = type;
    do {
        uint8_t b = rem % 128;
        rem /= 128;
        if (rem) b |= 0x80;
        out[n++] = b;
    } while (rem);
    return n;
}

static size_t put_str(uint8_t *out, const char *s, size_t len)
{
    out[0] = len >> 8;
    out[1] = len & 0xff;
    memcpy(out + 2, s, len);
    return len + 2;
}

static bool publish(const char *topic, const char *payload, size_t len, bool retain)
{
    uint8_t head[8 + 64];
    size_t tl = strlen(topic);
    if (tl > 64) return false;
    size_t n = put_header(head, 0x30 | (retain ? 1 : 0), 2 + tl + len);
    n += put_str(head + n, topic, tl);
    if (!send_all(head, n) || (len && !send_all(payload, len))) return false;
    s_tx++;
    return true;
}

static char *status_payload(bool online)
{
    settings_t *s = settings_get();
    net_info_t ni;
    net_get_info(&ni);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "online", online);
    cJSON_AddStringToObject(o, "id", device_id());
    cJSON_AddStringToObject(o, "name", s->name);
    if (online) {
        cJSON_AddStringToObject(o, "model", FW_MODEL);
        cJSON_AddStringToObject(o, "fw", FW_VERSION);
        cJSON_AddStringToObject(o, "ip", ni.sta_ip);
        cJSON_AddStringToObject(o, "ssid", ni.cur_ssid);
    }
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

static bool mqtt_connect(void)
{
    char *will = status_payload(false);
    if (!will) return false;
    const char *cid = device_id();
    size_t lc = strlen(cid), lwt = strlen(s_topic_status), lw = strlen(will);
    size_t lu = strlen(s_user), lp = strlen(s_pass);
    size_t rem = 10 + 2 + lc + 2 + lwt + 2 + lw + (lu ? 2 + lu : 0) + (lp ? 2 + lp : 0);
    uint8_t *b = malloc(rem + 8);
    if (!b) {
        free(will);
        return false;
    }
    size_t n = put_header(b, 0x10, rem);
    n += put_str(b + n, "MQTT", 4);
    b[n++] = 4;   /* protocol level 3.1.1 */
    uint8_t flags = 0x02 | 0x04 | 0x20;   /* clean session, will, retain the will */
    if (lu) flags |= 0x80;
    if (lp) flags |= 0x40;
    b[n++] = flags;
    b[n++] = KEEPALIVE_S >> 8;
    b[n++] = KEEPALIVE_S & 0xff;
    n += put_str(b + n, cid, lc);
    n += put_str(b + n, s_topic_status, lwt);
    n += put_str(b + n, will, lw);
    if (lu) n += put_str(b + n, s_user, lu);
    if (lp) n += put_str(b + n, s_pass, lp);
    bool ok = send_all(b, n);
    free(b);
    free(will);
    if (!ok) return false;

    uint8_t ack[4];
    if (!recv_all(ack, 4) || ack[0] != 0x20) {
        snprintf(s_err, sizeof(s_err), "брокер не ответил на вход");
        return false;
    }
    if (ack[3] != 0) {
        snprintf(s_err, sizeof(s_err), ack[3] == 4 || ack[3] == 5 ? "неверный логин или пароль" : "брокер отказал (код %d)", ack[3]);
        return false;
    }

    /* SUBSCRIBE tor/<id>/req, QoS 0 */
    size_t lt = strlen(s_topic_req);
    uint8_t sb[8 + 64];
    n = put_header(sb, 0x82, 2 + 2 + lt + 1);
    sb[n++] = 0;
    sb[n++] = 1;   /* packet id */
    n += put_str(sb + n, s_topic_req, lt);
    sb[n++] = 0;
    return send_all(sb, n);
}

static bool subscribe(const char *topic)
{
    size_t lt = strlen(topic);
    uint8_t sb[8 + 64];
    if (lt > 60) return false;
    size_t n = put_header(sb, 0x82, 2 + 2 + lt + 1);
    if (++s_pkt_id == 0) s_pkt_id = 2;
    sb[n++] = (uint8_t)(s_pkt_id >> 8);
    sb[n++] = (uint8_t)s_pkt_id;
    n += put_str(sb + n, topic, lt);
    sb[n++] = 0;
    return send_all(sb, n);
}

bool cloud_connected(void) { return s_connected; }

void cloud_on_message(cloud_msg_cb_t cb) { s_on_msg = cb; }

void cloud_subscribe(const char *topic)
{
    xSemaphoreTake(s_subs_lock, portMAX_DELAY);
    bool have = false;
    for (int i = 0; i < s_nsubs; i++) have |= !strcmp(s_subs[i], topic);
    if (!have && s_nsubs < SUBS_MAX) {
        snprintf(s_subs[s_nsubs++], sizeof(s_subs[0]), "%s", topic);
        s_subs_dirty = true;
    }
    xSemaphoreGive(s_subs_lock);
}

bool cloud_publish(const char *topic, const char *payload, bool retain)
{
    if (!s_outq || !s_host[0]) return false;
    out_msg_t m = {strdup(topic), strdup(payload ? payload : ""), retain};
    if (!m.topic || !m.payload || xQueueSend(s_outq, &m, 0) != pdTRUE) {
        free(m.topic);
        free(m.payload);
        return false;
    }
    return true;
}

static bool publish_status(void)
{
    char *p = status_payload(true);
    if (!p) return false;
    bool ok = publish(s_topic_status, p, strlen(p), true);
    free(p);
    snprintf(s_last_name, sizeof(s_last_name), "%s", settings_get()->name);
    return ok;
}

/* ------------------------------------------------------------------ requests */

static void run_request(void *arg)   /* in the HTTP server task */
{
    char *req = arg;
    char *out = api_handle(req, "cloud");
    free(req);
    if (out && xQueueSend(s_replies, &out, pdMS_TO_TICKS(1000)) != pdTRUE) free(out);
}

static void on_publish(uint8_t flags, uint8_t *body, size_t len)
{
    if (len < 2) return;
    size_t tl = (body[0] << 8) | body[1];
    if (2 + tl > len) return;
    size_t off = 2 + tl;
    if ((flags >> 1) & 3) off += 2;   /* QoS > 0: packet id (we subscribe with QoS 0) */
    if (off > len) return;
    if (tl != strlen(s_topic_req) || memcmp(body + 2, s_topic_req, tl)) {
        /* someone else's topic we subscribed to (link.c) */
        if (!s_on_msg || tl >= 96) return;
        char topic[96];
        memcpy(topic, body + 2, tl);
        topic[tl] = 0;
        size_t pl = len - off;
        char *pay = heap_caps_malloc(pl + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!pay) pay = malloc(pl + 1);
        if (!pay) return;
        memcpy(pay, body + off, pl);
        pay[pl] = 0;
        s_on_msg(topic, pay);
        free(pay);
        return;
    }
    size_t pl = len - off;
    char *req = heap_caps_malloc(pl + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!req) req = malloc(pl + 1);
    if (!req) return;
    memcpy(req, body + off, pl);
    req[pl] = 0;
    s_rx++;
    if (net_run_in_http_task(run_request, req) != 0) free(req);
}

/* one packet from the broker; false = connection broken */
static bool read_packet(int64_t *last_rx_us)
{
    uint8_t type;
    if (!recv_all(&type, 1)) return false;
    size_t rem = 0, mul = 1;
    for (int i = 0; i < 4; i++) {
        uint8_t b;
        if (!recv_all(&b, 1)) return false;
        rem += (b & 0x7f) * mul;
        mul *= 128;
        if (!(b & 0x80)) break;
    }
    *last_rx_us = esp_timer_get_time();
    if (rem > MAX_IN) {   /* too big: skip it */
        uint8_t tmp[256];
        while (rem) {
            size_t k = rem > sizeof(tmp) ? sizeof(tmp) : rem;
            if (!recv_all(tmp, k)) return false;
            rem -= k;
        }
        ESP_LOGW(TAG, "message too big, skipped");
        return true;
    }
    uint8_t *body = NULL;
    if (rem) {
        body = heap_caps_malloc(rem, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!body) body = malloc(rem);
        if (!body || !recv_all(body, rem)) {
            free(body);
            return false;
        }
    }
    if ((type & 0xf0) == 0x30) on_publish(type & 0x0f, body, rem);
    free(body);
    return true;
}

static void session(int fd)
{
    int64_t last_rx = esp_timer_get_time(), last_ping = last_rx, start = last_rx;
    while (!s_changed) {
        if (s_cur == 1 && s_br[0].host[0] && esp_timer_get_time() - start > BACK_TRY_S * 1000000LL) {
            snprintf(s_err, sizeof(s_err), "пробую снова основной брокер");
            return;
        }
        /* replies waiting to go out */
        char *out;
        while (xQueueReceive(s_replies, &out, 0) == pdTRUE) {
            bool ok = publish(s_topic_res, out, strlen(out), false);
            free(out);
            if (!ok) return;
        }
        if (strcmp(s_last_name, settings_get()->name) && !publish_status()) return;
        out_msg_t om;
        while (xQueueReceive(s_outq, &om, 0) == pdTRUE) {
            bool ok = publish(om.topic, om.payload, strlen(om.payload), om.retain);
            free(om.topic);
            free(om.payload);
            if (!ok) return;
        }
        if (s_subs_dirty) {
            s_subs_dirty = false;
            xSemaphoreTake(s_subs_lock, portMAX_DELAY);
            bool ok = true;
            for (int i = 0; i < s_nsubs && ok; i++) ok = subscribe(s_subs[i]);
            xSemaphoreGive(s_subs_lock);
            if (!ok) return;
        }

        int64_t now = esp_timer_get_time();
        if (now - last_ping > PING_EVERY_S * 1000000LL) {
            static const uint8_t ping[2] = {0xc0, 0};
            if (!send_all(ping, 2)) return;
            last_ping = now;
        }
        if (now - last_rx > (KEEPALIVE_S + PING_EVERY_S) * 1000000LL) {
            snprintf(s_err, sizeof(s_err), "брокер замолчал");
            return;
        }

        if (esp_tls_get_bytes_avail(s_tls) <= 0) {
            fd_set rd;
            FD_ZERO(&rd);
            FD_SET(fd, &rd);
            struct timeval wait = {.tv_sec = 0, .tv_usec = 100 * 1000};
            int r = select(fd + 1, &rd, NULL, NULL, &wait);
            if (r < 0) return;
            if (r == 0) continue;
        }
        if (!read_packet(&last_rx)) {
            snprintf(s_err, sizeof(s_err), "связь с брокером прервалась");
            return;
        }
    }
}

static void cloud_task(void *arg)
{
    int backoff_s = 2;
    for (;;) {
        if (s_changed) {
            s_changed = false;
            backoff_s = 2;
            s_cur = 0;
        }
        if (!s_br[0].host[0] && s_br[1].host[0]) s_cur = 1;   /* only a backup is set */
        net_info_t ni;
        net_get_info(&ni);
        if (!s_host[0] || !ni.sta_connected || net_internet_state() == 0) {
            if (!s_host[0]) s_err[0] = 0;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        s_tls = esp_tls_init();
        esp_tls_cfg_t cfg = {
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 15000,
        };
        int r = s_tls ? esp_tls_conn_new_sync(s_host, strlen(s_host), s_port, &cfg, s_tls) : -1;
        if (r == 1) {
            s_err[0] = 0;
            int fd = -1;
            esp_tls_get_conn_sockfd(s_tls, &fd);
            struct timeval tv = {.tv_sec = 15};   /* a stuck read ends the session */
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            if (mqtt_connect() && publish_status()) {
                s_subs_dirty = true;   /* (re)subscribe everything of link.c */
                s_connected = true;
                s_since_us = esp_timer_get_time();
                backoff_s = 2;
                ESP_LOGI(TAG, "connected to %s", s_host);
                session(fd);
                bool back_to_main = s_cur == 1 && !s_changed && !strcmp(s_err, "пробую снова основной брокер");
                if (!s_changed) ESP_LOGW(TAG, "disconnected: %s", s_err);
                static const uint8_t bye[2] = {0xe0, 0};
                if (s_changed || back_to_main) send_all(bye, 2);   /* clean exit: the app should see us go offline */
                if (back_to_main) {
                    s_connected = false;
                    esp_tls_conn_destroy(s_tls);
                    s_tls = NULL;
                    s_cur = 0;
                    continue;
                }
            } else if (!s_err[0]) {
                snprintf(s_err, sizeof(s_err), "не удалось войти на брокер");
            }
        } else {
            snprintf(s_err, sizeof(s_err), "нет соединения с %s:%d", s_host, s_port);
        }
        s_connected = false;
        if (s_tls) esp_tls_conn_destroy(s_tls);
        s_tls = NULL;
        if (s_changed) continue;
        /* the other broker, right away (main <-> backup) */
        int other = s_cur ^ 1;
        if (s_br[other].host[0]) {
            ESP_LOGW(TAG, "%s: switching to the %s broker %s", s_err, other ? "backup" : "main", s_br[other].host);
            s_cur = other;
            if (other == 1) continue;   /* main failed: try the backup at once */
        }
        ESP_LOGW(TAG, "%s, retry in %d s", s_err, backoff_s);
        for (int i = 0; i < backoff_s * 10 && !s_changed; i++) vTaskDelay(pdMS_TO_TICKS(100));
        if (backoff_s < 60) backoff_s *= 2;
    }
}

void cloud_start(void)
{
    const char *id = device_id();
    snprintf(s_topic_req, sizeof(s_topic_req), "tor/%s/req", id);
    snprintf(s_topic_res, sizeof(s_topic_res), "tor/%s/res", id);
    snprintf(s_topic_status, sizeof(s_topic_status), "tor/%s/status", id);
    load();
    s_replies = xQueueCreate(6, sizeof(char *));
    s_outq = xQueueCreate(16, sizeof(out_msg_t));
    s_subs_lock = xSemaphoreCreateMutex();
    /* TLS needs a big stack; it lives in PSRAM (this task never writes flash) */
    if (xTaskCreateWithCaps(cloud_task, "cloud", 12288, NULL, 3, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        xTaskCreate(cloud_task, "cloud", 8192, NULL, 3, NULL);
    }
}
