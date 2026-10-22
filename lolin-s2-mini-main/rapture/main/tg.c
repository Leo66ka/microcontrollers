#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "mdns.h"
#include "nvs.h"
#include "display.h"
#include "net.h"
#include "settings.h"
#include "tg.h"

static const char *TAG = "tg";

#define TOKEN_MAX 64
#define POLL_S    25

static char s_token[TOKEN_MAX + 1];
static volatile bool s_changed = true;
static SemaphoreHandle_t s_lock;
/* state for the app */
static char s_bot[48];
static char s_err[200];
static int64_t s_last_ok_us;
static uint32_t s_answered;
static esp_err_t s_http_err;   /* why the last HTTPS request failed */

/* ------------------------------------------------------------------ HTTP */

typedef struct { char *buf; size_t len, cap; } body_t;

static esp_err_t on_data(esp_http_client_event_t *e)
{
    body_t *b = e->user_data;
    if (e->event_id != HTTP_EVENT_ON_DATA || !b) return ESP_OK;
    if (b->len + e->data_len + 1 > b->cap) {
        size_t cap = (b->len + e->data_len + 1) * 2;
        if (cap > 64 * 1024) return ESP_FAIL;
        char *nb = realloc(b->buf, cap);
        if (!nb) return ESP_FAIL;
        b->buf = nb;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, e->data, e->data_len);
    b->len += e->data_len;
    b->buf[b->len] = 0;
    return ESP_OK;
}

/* POST JSON to url, reply body (malloc'd) or NULL; *status = HTTP status */
static char *post(const char *url, const char *json, int timeout_ms, int *status, bool tls)
{
    body_t b = {0};
    esp_http_client_config_t c = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = timeout_ms,
        .event_handler = on_data,
        .user_data = &b,
        .crt_bundle_attach = tls ? esp_crt_bundle_attach : NULL,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return NULL;
    esp_http_client_set_header(h, "Content-Type", "application/json");
    esp_http_client_set_post_field(h, json, (int)strlen(json));
    esp_err_t e = esp_http_client_perform(h);
    *status = e == ESP_OK ? esp_http_client_get_status_code(h) : -1;
    if (e != ESP_OK) {
        s_http_err = e;
        ESP_LOGW(TAG, "%s: %s", url[4] == 's' ? "https" : "http", esp_err_to_name(e));
    }
    esp_http_client_cleanup(h);
    if (e != ESP_OK) {
        free(b.buf);
        return NULL;
    }
    return b.buf ? b.buf : strdup("");
}

static cJSON *tg_call(const char *method, cJSON *args, int timeout_ms, int *status)
{
    char url[160];
    snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/%s", s_token, method);
    char *js = cJSON_PrintUnformatted(args);
    char *r = js ? post(url, js, timeout_ms, status, true) : NULL;
    free(js);
    cJSON *j = r ? cJSON_Parse(r) : NULL;
    free(r);
    return j;
}

/* ------------------------------------------------------------------ devices */

typedef struct { char name[32]; char ip[16]; char id[16]; char bot[48]; bool self; } dev_t_;

static int find_devices(dev_t_ *out, int max)
{
    int n = 0;
    memset(&out[0], 0, sizeof(out[0]));
    snprintf(out[n].name, sizeof(out[n].name), "%s", settings_get()->name);
    snprintf(out[n].id, sizeof(out[n].id), "%s", device_id());
    snprintf(out[n].bot, sizeof(out[n].bot), "%s", s_bot);
    out[n++].self = true;
    mdns_result_t *res = NULL;
    if (mdns_query_ptr("_tor", "_tcp", 2500, 20, &res) != ESP_OK) return n;
    for (mdns_result_t *r = res; r && n < max; r = r->next) {
        const char *name = r->instance_name ? r->instance_name : "", *id = "", *bot = "";
        for (size_t k = 0; k < r->txt_count; k++) {
            if (!r->txt[k].value) continue;
            if (!strcmp(r->txt[k].key, "name")) name = r->txt[k].value;
            if (!strcmp(r->txt[k].key, "id")) id = r->txt[k].value;
            if (!strcmp(r->txt[k].key, "tgbot")) bot = r->txt[k].value;
        }
        if (!strcmp(id, device_id())) name = NULL;
        if (!name) continue;   /* this board */
        char ip[16] = "";
        for (mdns_ip_addr_t *a = r->addr; a; a = a->next) {
            if (a->addr.type == ESP_IPADDR_TYPE_V4) snprintf(ip, sizeof(ip), IPSTR, IP2STR(&a->addr.u_addr.ip4));
        }
        if (!ip[0]) continue;
        bool dup = false;
        for (int k = 0; k < n; k++) dup |= !strcmp(out[k].ip, ip);
        if (dup) continue;
        memset(&out[n], 0, sizeof(out[n]));
        snprintf(out[n].name, sizeof(out[n].name), "%s", name);
        snprintf(out[n].ip, sizeof(out[n].ip), "%s", ip);
        snprintf(out[n].id, sizeof(out[n].id), "%s", id);
        snprintf(out[n].bot, sizeof(out[n].bot), "%s", bot);
        out[n++].self = false;
    }
    mdns_query_results_free(res);
    return n;
}

/* the screen text of one device (malloc'd) */
static char *screen_of(const dev_t_ *d)
{
    if (d->self) {
        char *t = malloc(1600);
        if (t) display_text(t, 1600);
        return t;
    }
    char url[48];
    snprintf(url, sizeof(url), "http://%s/api", d->ip);
    int st = 0;
    char *r = post(url, "{\"id\":1,\"cmd\":\"screen_text\"}", 4000, &st, false);
    cJSON *j = r ? cJSON_Parse(r) : NULL;
    free(r);
    char *out = NULL;
    cJSON *txt = cJSON_GetObjectItem(cJSON_GetObjectItem(j, "data"), "text");
    if (cJSON_IsString(txt)) {
        out = strdup(txt->valuestring);
    } else {
        char b[160];
        snprintf(b, sizeof(b), "%s\n(на этой прошивке нет текста экрана: обновите её до rapture)", d->name);
        if (!j) snprintf(b, sizeof(b), "%s\nне отвечает (%s)", d->name, d->ip);
        out = strdup(b);
    }
    cJSON_Delete(j);
    return out;
}

/* ------------------------------------------------------------------ messages */

static void lower_utf8(const char *in, char *out, size_t n)
{
    /* ASCII and Cyrillic capitals to lower case, spaces trimmed */
    while (*in == ' ' || *in == '/') in++;
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 3 < n;) {
        if (*p < 0x80) { out[o++] = (char)tolower(*p++); continue; }
        if (p[0] == 0xD0 && p[1] >= 0x90 && p[1] <= 0x9F) { out[o++] = (char)0xD0; out[o++] = (char)(p[1] + 0x20); p += 2; continue; }   /* А..П */
        if (p[0] == 0xD0 && p[1] >= 0xA0 && p[1] <= 0xAF) { out[o++] = (char)0xD1; out[o++] = (char)(p[1] - 0x20); p += 2; continue; }   /* Р..Я */
        if (p[0] == 0xD0 && p[1] == 0x81) { out[o++] = (char)0xD1; out[o++] = (char)0x91; p += 2; continue; }                           /* Ё */
        out[o++] = (char)*p++;
    }
    while (o && out[o - 1] == ' ') o--;
    out[o] = 0;
}

static void html_escape(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (; *in && o + 6 < n; in++) {
        const char *r = *in == '<' ? "&lt;" : *in == '>' ? "&gt;" : *in == '&' ? "&amp;" : NULL;
        if (r) { size_t l = strlen(r); memcpy(out + o, r, l); o += l; }
        else out[o++] = *in;
    }
    out[o] = 0;
}

static void reply(double chat, const char *html)
{
    cJSON *a = cJSON_CreateObject();
    cJSON_AddNumberToObject(a, "chat_id", chat);
    cJSON_AddStringToObject(a, "text", html);
    cJSON_AddStringToObject(a, "parse_mode", "HTML");
    int st;
    cJSON_Delete(tg_call("sendMessage", a, 10000, &st));
    cJSON_Delete(a);
    if (st == 200) s_answered++;
}

static void add_screen(char *buf, size_t n, const char *screen)
{
    size_t o = strlen(buf);
    EXT_RAM_BSS_ATTR static char esc[2400];
    html_escape(screen, esc, sizeof(esc));
    snprintf(buf + o, n - o, "%s<pre>%s</pre>", o ? "\n" : "", esc);
}

static void handle(double chat, const char *text)
{
    EXT_RAM_BSS_ATTR static dev_t_ devs[16];
    int n = find_devices(devs, 16);
    char q[96], nm[96];
    /* "[Zap 61b550]" (anything after the brackets is ignored for now) or the bare name */
    const char *lb = strchr(text, '['), *rb = lb ? strchr(lb, ']') : NULL;
    if (lb && rb && rb > lb + 1) {
        char inner[96];
        size_t l = (size_t)(rb - lb - 1) < sizeof(inner) - 1 ? (size_t)(rb - lb - 1) : sizeof(inner) - 1;
        memcpy(inner, lb + 1, l);
        inner[l] = 0;
        lower_utf8(inner, q, sizeof(q));
    } else {
        lower_utf8(text, q, sizeof(q));
    }
    char *msg = calloc(1, 4000);
    if (!msg) return;
    bool all = !strcmp(q, "все") || !strcmp(q, "all");
    bool list = !strcmp(q, "start") || !strcmp(q, "список") || !strcmp(q, "list") || !strcmp(q, "help");
    int shown = 0;
    if (!list) {
        for (int i = 0; i < n; i++) {
            lower_utf8(devs[i].name, nm, sizeof(nm));
            if (!all && strcmp(nm, q)) continue;
            char *s = screen_of(&devs[i]);
            if (s) {
                add_screen(msg, 4000, s);
                free(s);
                shown++;
            }
        }
    }
    if (!shown) {
        size_t o = (size_t)snprintf(msg, 4000, "%s", list ? "Устройства (напишите имя в квадратных скобках):\n"
                                                         : "Нет такого устройства. Напишите имя в квадратных скобках:\n");
        for (int i = 0; i < n && o < 3900; i++) {
            char esc[96];
            html_escape(devs[i].name, esc, sizeof(esc));
            o += (size_t)snprintf(msg + o, 4000 - o, "• <code>[%s]</code>\n", esc);
        }
        snprintf(msg + o, 4000 - o, "или <code>[все]</code>");
    }
    reply(chat, msg);
    free(msg);
}

/* ------------------------------------------------------------------ task */

static void load_token(void)
{
    nvs_handle_t h;
    s_token[0] = 0;
    if (nvs_open("tor", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(s_token);
    if (nvs_get_str(h, "tgtok", s_token, &len) != ESP_OK) s_token[0] = 0;
    nvs_close(h);
}

static bool s_leader;
static char s_leader_name[32];

/* among the boards serving the same bot, the lowest id polls Telegram */
static bool am_leader(void)
{
    EXT_RAM_BSS_ATTR static dev_t_ devs[16];
    int n = find_devices(devs, 16);
    const dev_t_ *best = &devs[0];
    for (int i = 1; i < n; i++) {
        if (strcmp(devs[i].bot, s_bot)) continue;
        if (strcmp(devs[i].id, best->id) < 0) best = &devs[i];
    }
    snprintf(s_leader_name, sizeof(s_leader_name), "%s", best->name);
    return best->self;
}

static void tg_task(void *arg)
{
    int64_t offset = 0, next_election = 0;
    while (1) {
        if (s_changed) {
            s_changed = false;
            offset = 0;
            s_bot[0] = 0;
            s_err[0] = 0;
            s_leader = false;
            net_set_tgbot("");
        }
        net_info_t ni;
        net_get_info(&ni);
        if (!s_token[0] || !ni.sta_connected) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        int st = 0;
        if (!s_bot[0]) {
            cJSON *a = cJSON_CreateObject();
            cJSON *me = tg_call("getMe", a, 10000, &st);
            cJSON_Delete(a);
            cJSON *u = cJSON_GetObjectItem(cJSON_GetObjectItem(me, "result"), "username");
            if (cJSON_IsString(u)) snprintf(s_bot, sizeof(s_bot), "%s", u->valuestring);
            else if (st == 401 || st == 404) snprintf(s_err, sizeof(s_err), "неверный токен");
            else snprintf(s_err, sizeof(s_err), "нет связи с Telegram (%s)", st < 0 ? esp_err_to_name(s_http_err) : "ответ сервера");
            cJSON_Delete(me);
            if (!s_bot[0]) {
                vTaskDelay(pdMS_TO_TICKS(st == 401 || st == 404 ? 60000 : 10000));
                continue;
            }
            ESP_LOGI(TAG, "bot @%s is on", s_bot);
            net_set_tgbot(s_bot);
            next_election = 0;
        }
        if (esp_timer_get_time() >= next_election) {
            bool was = s_leader;
            s_leader = am_leader();
            next_election = esp_timer_get_time() + 30000000LL;
            if (s_leader != was) ESP_LOGI(TAG, "%s", s_leader ? "polling Telegram for all boards" : "another board polls Telegram");
        }
        if (!s_leader) {
            s_last_ok_us = esp_timer_get_time();   /* standing by is fine */
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        cJSON *a = cJSON_CreateObject();
        cJSON_AddNumberToObject(a, "offset", (double)offset);
        cJSON_AddNumberToObject(a, "timeout", POLL_S);
        cJSON *types = cJSON_AddArrayToObject(a, "allowed_updates");
        cJSON_AddItemToArray(types, cJSON_CreateString("message"));
        cJSON *r = tg_call("getUpdates", a, (POLL_S + 10) * 1000, &st);
        cJSON_Delete(a);
        if (st == 409) {
            snprintf(s_err, sizeof(s_err), "этот токен уже опрашивает другой контроллер или программа");
        } else if (!r) {
            snprintf(s_err, sizeof(s_err), "нет связи с Telegram");
        } else {
            s_err[0] = 0;
            s_last_ok_us = esp_timer_get_time();
        }
        cJSON *it;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(r, "result")) {
            cJSON *id = cJSON_GetObjectItem(it, "update_id");
            if (cJSON_IsNumber(id) && id->valuedouble >= offset) offset = (int64_t)id->valuedouble + 1;
            cJSON *m = cJSON_GetObjectItem(it, "message");
            cJSON *text = cJSON_GetObjectItem(m, "text");
            cJSON *chat = cJSON_GetObjectItem(cJSON_GetObjectItem(m, "chat"), "id");
            if (cJSON_IsString(text) && cJSON_IsNumber(chat) && !s_changed) {
                ESP_LOGI(TAG, "asked: %s", text->valuestring);
                handle(chat->valuedouble, text->valuestring);
            }
        }
        cJSON_Delete(r);
        if (!r || st != 200) vTaskDelay(pdMS_TO_TICKS(st == 409 ? 30000 : 5000));
    }
}

void tg_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    load_token();
    /* TLS with the certificate bundle needs a big stack; it lives in PSRAM
     * (this task never writes flash: the token is saved from the API task) */
    if (xTaskCreateWithCaps(tg_task, "tg", 16384, NULL, 3, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        xTaskCreate(tg_task, "tg", 12288, NULL, 3, NULL);
    }
}

const char *tg_set_token(const char *token)
{
    size_t n = strlen(token);
    if (n > TOKEN_MAX) return "token too long";
    if (n && (!strchr(token, ':') || n < 30)) return "это не похоже на токен BotFather (123456:ABC...)";
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) return "nvs";
    if (n) nvs_set_str(h, "tgtok", token);
    else nvs_erase_key(h, "tgtok");
    nvs_commit(h);
    nvs_close(h);
    snprintf(s_token, sizeof(s_token), "%s", token);
    s_changed = true;
    return NULL;
}

cJSON *tg_status_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", s_token[0] != 0);
    cJSON_AddStringToObject(o, "bot", s_bot);
    cJSON_AddStringToObject(o, "error", s_err);
    cJSON_AddBoolToObject(o, "online", s_last_ok_us && esp_timer_get_time() - s_last_ok_us < (POLL_S + 20) * 1000000LL);
    cJSON_AddNumberToObject(o, "answered", s_answered);
    cJSON_AddBoolToObject(o, "leader", s_leader);
    cJSON_AddStringToObject(o, "leader_name", s_leader_name);
    return o;
}
