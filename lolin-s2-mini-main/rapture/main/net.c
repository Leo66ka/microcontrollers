#include <string.h>
#include <stdlib.h>
#include "health.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "mdns.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "api.h"
#include "net.h"
#include "settings.h"
#include "ota.h"
#include "clock.h"
#include "cfg.h"
#include "fx.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"

static const char *TAG = "net";

#define AP_FALLBACK_US   (20 * 1000 * 1000)
#define CONNECT_TIMEOUT  pdMS_TO_TICKS(15000)
#define MAX_BODY         (64 * 1024)   /* a whole preset with images */
#define SCAN_MAX         20

/* event group bits */
#define BIT_GOT_IP   BIT0
#define BIT_DISCONN  BIT1
#define BIT_WAKE     BIT2   /* settings changed, forced network or scan requested */

static esp_netif_t *s_sta, *s_ap;
static EventGroupHandle_t s_ev;
static volatile bool s_connected;
static volatile bool s_ap_on;
static char s_ip[16];
static char s_cur_ssid[33];          /* network we are connected to / trying */
static char s_ap_ssid[33];
static esp_timer_handle_t s_fallback_timer;

static char s_force_ssid[33];        /* user asked to switch to this network */
static volatile bool s_scan_req;
static SemaphoreHandle_t s_scan_done;
static SemaphoreHandle_t s_scan_lock;    /* protects the scan cache */
static wifi_ap_record_t s_scan[SCAN_MAX];
static uint16_t s_scan_n;

/* ------------------------------------------------------------------ Wi-Fi */

static void set_ap(bool on)
{
    if (on == s_ap_on) return;
    if (on) {
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        wifi_config_t ap = {0};
        strcpy((char *)ap.ap.ssid, s_ap_ssid);
        ap.ap.ssid_len = strlen(s_ap_ssid);
        strcpy((char *)ap.ap.password, AP_PASSWORD);
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.max_connection = 4;
        ap.ap.channel = 1;
        esp_wifi_set_config(WIFI_IF_AP, &ap);
        ESP_LOGW(TAG, "access point ON: '%s' pass '%s' -> http://192.168.4.1", s_ap_ssid, AP_PASSWORD);
    } else {
        esp_wifi_set_mode(WIFI_MODE_STA);
        ESP_LOGI(TAG, "access point OFF");
    }
    s_ap_on = on;
}

static void fallback_cb(void *arg)
{
    if (!s_connected) {
        set_ap(true);
    }
}

static void arm_fallback(void)
{
    esp_timer_stop(s_fallback_timer);
    esp_timer_start_once(s_fallback_timer, AP_FALLBACK_US);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_connected) {
            ESP_LOGW(TAG, "Wi-Fi '%s' lost", s_cur_ssid);
            arm_fallback();
        }
        s_connected = false;
        s_ip[0] = 0;
        xEventGroupSetBits(s_ev, BIT_DISCONN);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        esp_ip4addr_ntoa(&e->ip_info.ip, s_ip, sizeof(s_ip));
        s_connected = true;
        esp_timer_stop(s_fallback_timer);
        ESP_LOGI(TAG, "connected to '%s', IP %s", s_cur_ssid, s_ip);
        set_ap(false);
        clock_on_network_up();
        xEventGroupSetBits(s_ev, BIT_GOT_IP);
    }
}

/* Blocking scan into the cache. Works while connected; must not run during a connection attempt. */
static void do_scan(void)
{
    wifi_scan_config_t sc = { .show_hidden = false };
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    s_scan_n = SCAN_MAX;
    if (err != ESP_OK || esp_wifi_scan_get_ap_records(&s_scan_n, s_scan) != ESP_OK) {
        if (err != ESP_OK) ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
        s_scan_n = 0;
    }
    xSemaphoreGive(s_scan_lock);
    if (s_scan_req) {
        s_scan_req = false;
        xSemaphoreGive(s_scan_done);
    }
}

/* Best saved network in the last scan (records are sorted by RSSI).
 * Prefers the forced one; skips networks that already failed this round. */
static int pick_network(const bool *failed, wifi_net_t *out)
{
    settings_t *s = settings_get();
    int best = -1;
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    for (int r = 0; r < s_scan_n && best < 0; r++) {
        const char *ssid = (const char *)s_scan[r].ssid;
        if (s_force_ssid[0] && strcmp(ssid, s_force_ssid) != 0) continue;
        int i = settings_wifi_find(ssid);
        if (i >= 0 && !failed[i]) best = i;
    }
    if (best < 0 && s_force_ssid[0]) {
        /* forced network not in range (or failed): fall back to any saved one */
        for (int r = 0; r < s_scan_n && best < 0; r++) {
            int i = settings_wifi_find((const char *)s_scan[r].ssid);
            if (i >= 0 && !failed[i]) best = i;
        }
    }
    xSemaphoreGive(s_scan_lock);
    if (best >= 0) *out = s->nets[best];
    return best;
}

/*
 * Connection manager: scans, connects to the strongest saved network,
 * re-scans when the link drops, switches on request.
 */
static void wifi_task(void *arg)
{
    bool failed[WIFI_MAX_NETS] = {0};

    while (1) {
        settings_t *s = settings_get();

        if (s_connected) {
            xEventGroupWaitBits(s_ev, BIT_WAKE | BIT_DISCONN, pdTRUE, pdFALSE, portMAX_DELAY);
            if (!s_connected) continue;
            if (s_scan_req) do_scan();
            bool gone = settings_wifi_find(s_cur_ssid) < 0;
            bool switch_req = s_force_ssid[0] && strcmp(s_force_ssid, s_cur_ssid) != 0;
            if (gone || switch_req) {
                ESP_LOGI(TAG, "leaving '%s' (%s)", s_cur_ssid, gone ? "removed" : "switching");
                esp_wifi_disconnect();
                xEventGroupWaitBits(s_ev, BIT_DISCONN, pdTRUE, pdFALSE, pdMS_TO_TICKS(3000));
            } else if (s_force_ssid[0]) {
                s_force_ssid[0] = 0;   /* already on the requested network */
            }
            continue;
        }

        if (s->net_count == 0) {
            s_cur_ssid[0] = 0;
            s_force_ssid[0] = 0;
            set_ap(true);
            if (s_scan_req) do_scan();
            xEventGroupWaitBits(s_ev, BIT_WAKE, pdTRUE, pdFALSE, portMAX_DELAY);
            continue;
        }

        do_scan();
        wifi_net_t net;
        int idx = pick_network(failed, &net);
        if (idx < 0) {
            bool any_failed = false;
            for (int i = 0; i < WIFI_MAX_NETS; i++) any_failed |= failed[i];
            if (any_failed) {
                memset(failed, 0, sizeof(failed));   /* new round: try them all again */
            } else {
                ESP_LOGI(TAG, "no saved network in range");
            }
            s_cur_ssid[0] = 0;
            /* scanning hops channels and disturbs clients of our own AP: scan less often then */
            xEventGroupWaitBits(s_ev, BIT_WAKE, pdTRUE, pdFALSE, pdMS_TO_TICKS(s_ap_on ? 30000 : 8000));
            continue;
        }

        strcpy(s_cur_ssid, net.ssid);
        wifi_config_t sta = {0};
        strncpy((char *)sta.sta.ssid, net.ssid, sizeof(sta.sta.ssid));
        strncpy((char *)sta.sta.password, net.pass, sizeof(sta.sta.password));
        sta.sta.threshold.authmode = net.pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
        esp_wifi_set_config(WIFI_IF_STA, &sta);
        ESP_LOGI(TAG, "connecting to '%s'", net.ssid);
        xEventGroupClearBits(s_ev, BIT_GOT_IP | BIT_DISCONN);
        esp_wifi_connect();
        EventBits_t b = xEventGroupWaitBits(s_ev, BIT_GOT_IP | BIT_DISCONN | BIT_WAKE, pdTRUE, pdFALSE,
                                            CONNECT_TIMEOUT);
        if (b & BIT_GOT_IP) {
            memset(failed, 0, sizeof(failed));
            if (!strcmp(s_force_ssid, net.ssid)) s_force_ssid[0] = 0;
            continue;
        }
        esp_wifi_disconnect();
        xEventGroupWaitBits(s_ev, BIT_DISCONN, pdTRUE, pdFALSE, pdMS_TO_TICKS(2000));
        if (b & BIT_WAKE) {
            continue;   /* interrupted by a request: not this network's fault */
        }
        ESP_LOGW(TAG, "could not connect to '%s' (wrong password or weak signal)", net.ssid);
        failed[idx] = true;
        if (!strcmp(s_force_ssid, net.ssid)) s_force_ssid[0] = 0;
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void net_reconnect(void)
{
    if (settings_get()->net_count > 0 && !s_connected) arm_fallback();
    xEventGroupSetBits(s_ev, BIT_WAKE);
}

void net_connect_to(const char *ssid)
{
    strncpy(s_force_ssid, ssid, sizeof(s_force_ssid) - 1);
    net_reconnect();
}

cJSON *net_scan_json(void)
{
    s_scan_req = true;
    xSemaphoreTake(s_scan_done, 0);            /* drop a stale "done" */
    xEventGroupSetBits(s_ev, BIT_WAKE);
    if (xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(20000)) != pdTRUE) {
        s_scan_req = false;
        return NULL;
    }

    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "networks");
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    for (int i = 0; i < s_scan_n; i++) {
        const char *ssid = (const char *)s_scan[i].ssid;
        if (!ssid[0]) continue;
        bool dup = false;   /* records are sorted by RSSI: keep the strongest of each SSID */
        for (int j = 0; j < i; j++) {
            if (!strcmp(ssid, (const char *)s_scan[j].ssid)) { dup = true; break; }
        }
        if (dup) continue;
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "ssid", ssid);
        cJSON_AddNumberToObject(it, "rssi", s_scan[i].rssi);
        cJSON_AddBoolToObject(it, "secure", s_scan[i].authmode != WIFI_AUTH_OPEN);
        cJSON_AddBoolToObject(it, "saved", settings_wifi_find(ssid) >= 0);
        cJSON_AddItemToArray(arr, it);
    }
    xSemaphoreGive(s_scan_lock);
    return o;
}

void net_get_info(net_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->sta_connected = s_connected;
    strcpy(out->sta_ip, s_ip);
    strcpy(out->cur_ssid, s_cur_ssid);
    if (s_connected) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi = ap.rssi;
    }
    out->ap_active = s_ap_on;
    strcpy(out->ap_ssid, s_ap_ssid);
    snprintf(out->hostname, sizeof(out->hostname), "%s.local", device_id());
}

/* ------------------------------------------------------------------ link monitor
 * Signal level sampled every 500 ms (250 ms while the app watches it live),
 * internet checked every 30 s (every 3 s while live):
 *   gateway  - TCP to the router port 80 (an answer or a refusal both count)
 *   dns      - name lookup
 *   internet - TCP to 1.1.1.1:443, else 8.8.8.8:53; connect time = latency
 */

#define RSSI_HIST 120
static int8_t s_rssi_hist[RSSI_HIST];
static int s_rssi_n, s_rssi_pos;
static volatile int64_t s_live_until;
static struct {
    bool checked, gateway, dns, internet;
    int latency_ms;
    int64_t checked_at, last_ok_at, down_since;
    uint32_t checks, fails;
} s_inet;
static SemaphoreHandle_t s_mon_lock;

static int tcp_probe(uint32_t ip_be, uint16_t port, int timeout_ms, bool refused_ok)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = ip_be};
    int64_t t0 = esp_timer_get_time();
    int r = connect(fd, (struct sockaddr *)&a, sizeof(a)), res = -1;
    if (r == 0) {
        res = 0;
    } else if (errno == EINPROGRESS) {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(fd, &w);
        struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
        if (select(fd + 1, NULL, &w, NULL, &tv) > 0) {
            int err = 0;
            socklen_t len = sizeof(err);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
            if (err == 0 || (refused_ok && err == ECONNREFUSED)) res = 0;
        }
    } else if (refused_ok && errno == ECONNREFUSED) {
        res = 0;
    }
    close(fd);
    return res == 0 ? (int)((esp_timer_get_time() - t0) / 1000) : -1;
}

static void check_internet(void)
{
    bool gw = false, dns = false, inet = false;
    int lat = -1;
    esp_netif_ip_info_t ip;
    if (!s_connected) {   /* no Wi-Fi: nothing to check, start over when it connects */
        xSemaphoreTake(s_mon_lock, portMAX_DELAY);
        s_inet.checked = false;
        xSemaphoreGive(s_mon_lock);
        return;
    }
    if (esp_netif_get_ip_info(s_sta, &ip) == ESP_OK) {
        gw = ip.gw.addr && tcp_probe(ip.gw.addr, 80, 1500, true) >= 0;
        struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res = NULL;
        dns = getaddrinfo("connectivitycheck.gstatic.com", "80", &hints, &res) == 0 && res;
        if (res) freeaddrinfo(res);
        lat = tcp_probe(inet_addr("1.1.1.1"), 443, 3000, false);
        if (lat < 0) lat = tcp_probe(inet_addr("8.8.8.8"), 53, 3000, false);
        inet = lat >= 0;
    }
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mon_lock, portMAX_DELAY);
    bool was = s_inet.internet || !s_inet.checked;
    s_inet.checked = true;
    s_inet.gateway = gw;
    s_inet.dns = dns;
    s_inet.internet = inet;
    s_inet.latency_ms = lat;
    s_inet.checked_at = now;
    s_inet.checks++;
    if (inet) {
        s_inet.last_ok_at = now;
        s_inet.down_since = 0;
    } else {
        s_inet.fails++;
        if (was || !s_inet.down_since) s_inet.down_since = now;
    }
    xSemaphoreGive(s_mon_lock);
    if (was != inet) ESP_LOGW(TAG, "internet %s", inet ? "back" : "lost");
}

static void monitor_task(void *arg)
{
    int64_t next_check = 0;
    bool was_conn = false;
    for (;;) {
        health_beat(HB_NET);
        int64_t now = esp_timer_get_time();
        bool live = now < s_live_until;
        if (s_connected != was_conn) {
            was_conn = s_connected;
            next_check = now + (was_conn ? 2000000LL : 0);   /* first check 2 s after getting an IP */
        }
        wifi_ap_record_t ap;
        int8_t r = (s_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? ap.rssi : 0;
        xSemaphoreTake(s_mon_lock, portMAX_DELAY);
        s_rssi_hist[s_rssi_pos] = r;
        s_rssi_pos = (s_rssi_pos + 1) % RSSI_HIST;
        if (s_rssi_n < RSSI_HIST) s_rssi_n++;
        xSemaphoreGive(s_mon_lock);
        if (now >= next_check) {
            check_internet();
            next_check = esp_timer_get_time() + (live ? 3000000LL : 30000000LL);
        } else if (live && next_check - now > 3000000LL) {
            next_check = now;   /* app just started watching: check right away */
        }
        vTaskDelay(pdMS_TO_TICKS(live ? 250 : 500));
    }
}

int net_quality(int rssi)
{
    if (rssi >= 0) return 0;
    int q = 2 * (rssi + 100);
    return q < 0 ? 0 : q > 100 ? 100 : q;
}

int net_internet_state(void)
{
    if (!s_connected) return 0;
    if (!s_inet.checked) return -1;
    return s_inet.internet ? 1 : 0;
}

cJSON *net_live_json(int samples)
{
    s_live_until = esp_timer_get_time() + 6000000LL;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "connected", s_connected);
    cJSON_AddStringToObject(o, "ssid", s_cur_ssid);
    cJSON_AddStringToObject(o, "ip", s_ip);
    cJSON_AddBoolToObject(o, "ap_active", s_ap_on);
    wifi_ap_record_t ap;
    if (s_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        char b[18];
        snprintf(b, sizeof(b), "%02x:%02x:%02x:%02x:%02x:%02x", ap.bssid[0], ap.bssid[1], ap.bssid[2], ap.bssid[3],
                 ap.bssid[4], ap.bssid[5]);
        cJSON_AddStringToObject(o, "bssid", b);
        cJSON_AddNumberToObject(o, "channel", ap.primary);
        cJSON_AddNumberToObject(o, "rssi", ap.rssi);
        cJSON_AddNumberToObject(o, "quality", net_quality(ap.rssi));
        cJSON_AddStringToObject(o, "phy", ap.phy_11n ? "802.11n" : ap.phy_11g ? "802.11g" : "802.11b");
        esp_netif_ip_info_t ip;
        if (esp_netif_get_ip_info(s_sta, &ip) == ESP_OK) {
            char g[16];
            esp_ip4addr_ntoa(&ip.gw, g, sizeof(g));
            cJSON_AddStringToObject(o, "gateway_ip", g);
        }
    }
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mon_lock, portMAX_DELAY);
    /* recent samples, oldest first; 0 = not connected */
    if (samples > s_rssi_n) samples = s_rssi_n;
    if (samples < 0) samples = 0;
    cJSON *h = cJSON_AddArrayToObject(o, "history");
    int mn = 0, mx = -128, sum = 0, cnt = 0;
    for (int i = samples; i > 0; i--) {
        int v = s_rssi_hist[(s_rssi_pos - i + RSSI_HIST) % RSSI_HIST];
        cJSON_AddItemToArray(h, cJSON_CreateNumber(v));
        if (v < 0) {
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            sum += v;
            cnt++;
        }
    }
    if (cnt) {
        cJSON_AddNumberToObject(o, "rssi_min", mn);
        cJSON_AddNumberToObject(o, "rssi_max", mx);
        cJSON_AddNumberToObject(o, "rssi_avg", sum / cnt);
    }
    cJSON_AddNumberToObject(o, "sample_ms", 250);
    cJSON *in = cJSON_AddObjectToObject(o, "internet");
    cJSON_AddBoolToObject(in, "checked", s_inet.checked);
    cJSON_AddBoolToObject(in, "ok", s_inet.internet);
    cJSON_AddBoolToObject(in, "gateway", s_inet.gateway);
    cJSON_AddBoolToObject(in, "dns", s_inet.dns);
    cJSON_AddNumberToObject(in, "latency_ms", s_inet.latency_ms);
    cJSON_AddNumberToObject(in, "checked_ago_s", s_inet.checked ? (double)((now - s_inet.checked_at) / 1000000) : -1);
    cJSON_AddNumberToObject(in, "down_s", s_inet.down_since ? (double)((now - s_inet.down_since) / 1000000) : 0);
    cJSON_AddNumberToObject(in, "checks", s_inet.checks);
    cJSON_AddNumberToObject(in, "fails", s_inet.fails);
    xSemaphoreGive(s_mon_lock);
    return o;
}

/* ------------------------------------------------------------------ mDNS */

static void mdns_setup(void)
{
    ESP_ERROR_CHECK(mdns_init());
    mdns_hostname_set(device_id());
    net_update_name();
}

static char s_tgbot[48];

/* tg.c: the bot this board serves ("" = none); published so boards with the same bot elect one poller */
void net_set_tgbot(const char *bot)
{
    snprintf(s_tgbot, sizeof(s_tgbot), "%s", bot ? bot : "");
    if (mdns_service_exists("_tor", "_tcp", NULL)) {
        if (s_tgbot[0]) mdns_service_txt_item_set("_tor", "_tcp", "tgbot", s_tgbot);
        else mdns_service_txt_item_remove("_tor", "_tcp", "tgbot");
    }
}

void net_update_name(void)
{
    settings_t *s = settings_get();
    mdns_instance_name_set(s->name);
    if (mdns_service_exists("_tor", "_tcp", NULL)) {
        mdns_service_remove("_tor", "_tcp");
    }
    mdns_txt_item_t txt[] = {
        {"id", device_id()},
        {"name", s->name},
        {"model", FW_MODEL},
        {"fw", FW_VERSION},
    };
    mdns_service_add(s->name, "_tor", "_tcp", 80, txt, sizeof(txt) / sizeof(txt[0]));
    if (s_tgbot[0]) mdns_service_txt_item_set("_tor", "_tcp", "tgbot", s_tgbot);
}

/* ------------------------------------------------------------------ HTTP */

static void cors(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
}

static esp_err_t send_api(httpd_req_t *req, const char *body)
{
    char *out = api_handle(body, "http");
    cors(req);
    httpd_resp_set_type(req, "application/json");
    /* one request per connection: idle kept-alive sockets of apps would use up
     * the ~10 sockets of the chip, then nobody gets in */
    httpd_resp_set_hdr(req, "Connection", "close");
    esp_err_t e = httpd_resp_sendstr(req, out ? out : "{\"ok\":false,\"error\":\"oom\"}");
    free(out);
    httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    return e;
}

static esp_err_t h_api_post(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > MAX_BODY) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body size");
        return ESP_FAIL;
    }
    char *body = malloc(req->content_len + 1);
    if (!body) return ESP_ERR_NO_MEM;
    int got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, body + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) { free(body); return ESP_FAIL; }
        got += r;
    }
    body[got] = 0;
    esp_err_t e = send_api(req, body);
    free(body);
    return e;
}

static esp_err_t h_api_get(httpd_req_t *req)
{
    /* GET /api/status, /api/info, /api/get_config */
    const char *cmd = req->uri + strlen("/api/");
    char body[64];
    snprintf(body, sizeof(body), "{\"cmd\":\"%.32s\"}", cmd);
    return send_api(req, body);
}

static esp_err_t h_options(httpd_req_t *req)
{
    cors(req);
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static const char INDEX_HTML[] =
    "<!doctype html><meta name=viewport content='width=device-width'>"
    "<title>Tears Of Rapture</title>"
    "<body style='font:16px system-ui;background:#111;color:#eee;padding:16px'>"
    "<h3>Tears Of Rapture controller</h3><pre id=s>...</pre>"
    "<p>Use the Tears Of Rapture app for control. JSON API: POST /api</p>"
    "<script>setInterval(async()=>{try{let r=await fetch('/api/status');"
    "s.textContent=JSON.stringify((await r.json()).data,null,2)}catch(e){s.textContent=e}},1000)</script>";

static esp_err_t h_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, INDEX_HTML, sizeof(INDEX_HTML) - 1);
}

/* WebSocket /ws: text frames = JSON commands (same as /api, reply on the socket),
 * binary frames = live LED pixels: [1][gpio][from hi][from lo][r g b ...] */
static esp_err_t h_ws(httpd_req_t *req)
{
    if (req->method == HTTP_GET) return ESP_OK;   /* handshake done */
    httpd_ws_frame_t f = {0};
    esp_err_t e = httpd_ws_recv_frame(req, &f, 0);
    if (e != ESP_OK) return e;
    if (f.len > MAX_BODY) return ESP_FAIL;
    uint8_t *buf = malloc(f.len + 1);
    if (!buf) return ESP_ERR_NO_MEM;
    f.payload = buf;
    e = f.len ? httpd_ws_recv_frame(req, &f, f.len) : ESP_OK;
    if (e == ESP_OK) {
        buf[f.len] = 0;
        if (f.type == HTTPD_WS_TYPE_TEXT) {
            char *out = api_handle((const char *)buf, "ws");
            if (out) {
                httpd_ws_frame_t r = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)out, .len = strlen(out)};
                httpd_ws_send_frame(req, &r);
                free(out);
            }
        } else if (f.type == HTTPD_WS_TYPE_BINARY && f.len >= 4 && buf[0] == 1) {
            int pin = cfg_pin_index(buf[1]);
            fx_pixels(pin, buf[2] << 8 | buf[3], buf + 4, (f.len - 4) / 3, 5000);
        }
    }
    free(buf);
    return e;
}

static httpd_handle_t s_httpd;

int net_run_in_http_task(void (*fn)(void *), void *arg)
{
    if (!s_httpd) return -1;
    return httpd_queue_work(s_httpd, fn, arg) == ESP_OK ? 0 : -1;
}

static void http_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;
    httpd_handle_t srv;
    ESP_ERROR_CHECK(httpd_start(&srv, &cfg));
    s_httpd = srv;

    httpd_uri_t uris[] = {
        {.uri = "/api",   .method = HTTP_POST,    .handler = h_api_post},
        {.uri = "/api",   .method = HTTP_OPTIONS, .handler = h_options},
        {.uri = "/api/*", .method = HTTP_GET,     .handler = h_api_get},
        {.uri = "/",      .method = HTTP_GET,     .handler = h_index},
        {.uri = "/ws",    .method = HTTP_GET,     .handler = h_ws, .is_websocket = true},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    ota_register(srv);
}

/* ------------------------------------------------------------------ start */

void net_start(void)
{
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "TOR-%s", device_id() + 4);
    s_ev = xEventGroupCreate();
    s_scan_done = xSemaphoreCreateBinary();
    s_scan_lock = xSemaphoreCreateMutex();
    s_mon_lock = xSemaphoreCreateMutex();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, device_id());

    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wcfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));   /* we keep creds in our own NVS */
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL));

    const esp_timer_create_args_t targs = {.callback = fallback_cb, .name = "ap_fallback"};
    ESP_ERROR_CHECK(esp_timer_create(&targs, &s_fallback_timer));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    if (settings_get()->net_count > 0) {
        arm_fallback();
    } else {
        ESP_LOGW(TAG, "no Wi-Fi configured");
    }
#ifdef TOR_TEST_NO_WIFI
    ESP_LOGE(TAG, "TEST BUILD: Wi-Fi disabled on purpose (OTA rollback test)");
#else
    xTaskCreate(wifi_task, "wifi_mgr", 4096, NULL, 4, NULL);
    xTaskCreate(monitor_task, "net_mon", 4096, NULL, 2, NULL);
#endif

    mdns_setup();
    http_start();
}
