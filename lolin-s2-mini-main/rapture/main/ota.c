/*
 * Firmware update over Wi-Fi: POST /ota with the raw pump_controller.bin.
 *
 * The image goes to the other OTA slot; the bootloader boots it once in
 * "pending verify" state. ota_mark_valid_when_healthy() confirms it only after
 * the new firmware runs fine (Wi-Fi back if it was configured).
 * If it crashes or never gets Wi-Fi back, the chip reboots and the bootloader
 * rolls back to the previous firmware. Channel outputs are held during the reboot.
 */
#include <string.h>
#include <sys/param.h>
#include <stdlib.h>
#include "health.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "net.h"
#include "ota.h"
#include "settings.h"

static const char *TAG = "ota";
static volatile bool s_busy;
static volatile int s_progress = -1;    /* 0..100 while receiving, -1 idle */

#define CHUNK 4096
/* time for the new firmware to get Wi-Fi back: a board far from the router
 * can need more than a minute to reconnect */
#define HEALTH_TIMEOUT_US (180LL * 1000 * 1000)

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

static esp_err_t reply(httpd_req_t *req, bool ok, const char *msg, const esp_app_desc_t *desc)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", ok);
    if (ok) {
        cJSON *d = cJSON_AddObjectToObject(o, "data");
        cJSON_AddStringToObject(d, "version", desc->version);
        cJSON_AddStringToObject(d, "project", desc->project_name);
        cJSON_AddStringToObject(d, "build", desc->time);
        cJSON_AddStringToObject(d, "date", desc->date);
        cJSON_AddStringToObject(d, "message", msg);
    } else {
        cJSON_AddStringToObject(o, "error", msg);
    }
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t e = httpd_resp_sendstr(req, out);
    free(out);
    return e;
}

/* The first chunk of an image holds its header and app description: NULL if it is
 * a rapture image for this chip (or any program with allow_other), else why not. */
static const char *check_image(const char *buf, int len, bool allow_other, esp_app_desc_t *out)
{
    const size_t desc_off = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
    if (len < (int)(desc_off + sizeof(esp_app_desc_t)) || (uint8_t)buf[0] != ESP_IMAGE_HEADER_MAGIC)
        return "not an ESP32 firmware image";
    const esp_image_header_t *ih = (const esp_image_header_t *)buf;
    if (ih->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) return "firmware is for another chip";
    memcpy(out, buf + desc_off, sizeof(*out));
    if (out->magic_word != ESP_APP_DESC_MAGIC_WORD) return "image has no app description";
    const esp_app_desc_t *me = esp_app_get_description();
    if (strncmp(out->project_name, me->project_name, sizeof(out->project_name)) != 0 && !allow_other)
        return "different program: confirm in the app to install it";   /* /ota?allow_other=1 */
    return NULL;
}

/* An update arriving proves the network works: confirm a firmware still on probation
 * (otherwise esp_ota_begin refuses while a rollback is pending). */
static void confirm_running(void)
{
    esp_ota_img_states_t run_state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &run_state) == ESP_OK &&
        run_state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGW(TAG, "current firmware confirmed early (an update arrived)");
    }
}

static esp_err_t h_ota(httpd_req_t *req)
{
    if (s_busy) return reply(req, false, "update already running", NULL);

    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    if (!target) return reply(req, false, "no OTA partition", NULL);
    if (req->content_len <= 0) return reply(req, false, "Content-Length required", NULL);
    if (req->content_len > target->size) return reply(req, false, "image too big for the OTA slot", NULL);

    bool allow_other = false;
    char q[64];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        char v[8];
        allow_other = httpd_query_key_value(q, "allow_other", v, sizeof(v)) == ESP_OK && v[0] == '1';
    }

    confirm_running();

    char *buf = malloc(CHUNK);
    if (!buf) return reply(req, false, "out of memory", NULL);

    s_busy = true;
    s_progress = 0;
    health_long_job(true);   /* flash writes: give the ULP watchdog more time */
    ESP_LOGW(TAG, "receiving %d bytes into %s (outputs are held)", req->content_len, target->label);

    esp_ota_handle_t h = 0;
    bool begun = false;
    const char *err = NULL;
    esp_app_desc_t new_desc = {0};
    int got = 0, last_logged = -10, idle = 0;

    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf, MIN(CHUNK, req->content_len - got));
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            /* the sender went away without closing: do not hold the web server forever */
            if (++idle >= 6) { err = "no data for 30 s, upload dropped"; break; }
            continue;
        }
        idle = 0;
        if (r <= 0) { err = "connection lost during upload"; break; }

        if (!begun) {
            if ((err = check_image(buf, r, allow_other, &new_desc))) break;
            if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) { err = "esp_ota_begin failed"; break; }
            begun = true;
        }
        if (esp_ota_write(h, buf, r) != ESP_OK) { err = "flash write failed"; break; }
        got += r;
        s_progress = (int)((int64_t)got * 100 / req->content_len);
        if (s_progress - last_logged >= 10) {
            last_logged = s_progress;
            ESP_LOGI(TAG, "%d%%", s_progress);
        }
    }
    free(buf);

    if (!err && begun) {
        esp_err_t e = esp_ota_end(h);   /* verifies the whole image (checksum / hash) */
        begun = false;
        if (e == ESP_ERR_OTA_VALIDATE_FAILED) err = "image is corrupted (validation failed)";
        else if (e != ESP_OK) err = "esp_ota_end failed";
        else if (esp_ota_set_boot_partition(target) != ESP_OK) err = "cannot set boot partition";
    }
    if (begun) esp_ota_abort(h);
    s_busy = false;
    s_progress = -1;
    health_long_job(false);

    if (err) {
        ESP_LOGE(TAG, "update failed: %s", err);
        return reply(req, false, err, NULL);
    }
    ESP_LOGW(TAG, "update to %s %s (%s %s) written, rebooting the main CPU", new_desc.project_name, new_desc.version, new_desc.date, new_desc.time);
    esp_err_t e = reply(req, true, "written, rebooting", &new_desc);
    health_stop_watch();   /* the new program may not feed the ULP; rapture turns it on again at boot */
    xTaskCreate(reboot_task, "ota_reboot", 2048, NULL, 5, NULL);
    return e;
}

/* ------------------------------------------------------------------ update from a link */

/* "ota_url": the board downloads the image itself (http or https, redirects
 * followed, e.g. a GitHub release file), so an update also works through the
 * cloud. Same checks and the same health check after the reboot as POST /ota. */
typedef struct { char *url; bool allow_other; } url_job_t;
static char s_url_state[160];   /* last result, for info: "" / "downloading" / error */

/* Flash work stays out of the download task: its stack is in PSRAM, which is
 * switched off while the flash is written (a crash: int_wdt). The writer has a
 * small stack in internal RAM and takes the chunks from a queue. */
typedef struct { uint8_t *data; int len; } chunk_t;   /* len 0 = end, -1 = abort */
static QueueHandle_t s_chunks;
static SemaphoreHandle_t s_wdone;
static const char *s_werr;
static const esp_partition_t *s_wtarget;

static void writer_task(void *arg)
{
    esp_ota_handle_t oh = 0;
    bool begun = false;
    const char *err = NULL;
    confirm_running();
    if (esp_ota_begin(s_wtarget, OTA_WITH_SEQUENTIAL_WRITES, &oh) != ESP_OK) err = "esp_ota_begin failed";
    else begun = true;
    chunk_t c;
    while (xQueueReceive(s_chunks, &c, portMAX_DELAY) == pdTRUE) {
        if (c.len > 0) {
            if (!err && esp_ota_write(oh, c.data, c.len) != ESP_OK) err = "flash write failed";
            free(c.data);
            continue;
        }
        if (c.len < 0 && !err) err = "download stopped";
        break;
    }
    if (!err) {
        esp_err_t e = esp_ota_end(oh);   /* verifies the whole image */
        begun = false;
        if (e == ESP_ERR_OTA_VALIDATE_FAILED) err = "image is corrupted (validation failed)";
        else if (e != ESP_OK) err = "esp_ota_end failed";
        else if (esp_ota_set_boot_partition(s_wtarget) != ESP_OK) err = "cannot set boot partition";
    }
    if (begun) esp_ota_abort(oh);
    s_werr = err;
    xSemaphoreGive(s_wdone);
    vTaskDelete(NULL);
}

static void url_task(void *arg)
{
    url_job_t *job = arg;
    const char *err = NULL;
    esp_app_desc_t new_desc = {0};
    bool writing = false;
    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    if (!s_chunks) s_chunks = xQueueCreate(3, sizeof(chunk_t));
    if (!s_wdone) s_wdone = xSemaphoreCreateBinary();
    esp_http_client_config_t c = {
        .url = job->url,
        .timeout_ms = 20000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
    };
    esp_http_client_handle_t h = target && s_chunks && s_wdone ? esp_http_client_init(&c) : NULL;
    if (!h) err = !target ? "no OTA partition" : "out of memory";
    int64_t len = 0;
    for (int hop = 0; !err && hop < 6; hop++) {   /* redirects: GitHub -> its file storage */
        if (esp_http_client_open(h, 0) != ESP_OK) { err = "cannot connect to the server"; break; }
        len = esp_http_client_fetch_headers(h);
        int code = esp_http_client_get_status_code(h);
        if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
            esp_http_client_set_redirection(h);
            esp_http_client_close(h);
            continue;
        }
        if (code != 200) {
            snprintf(s_url_state, sizeof(s_url_state), "server answered HTTP %d", code);
            err = s_url_state;
        } else if (len > (int64_t)target->size) {
            err = "image too big for the OTA slot";
        }
        break;
    }
    if (!err && esp_http_client_get_status_code(h) != 200) err = "too many redirects";
    if (!err) {
        ESP_LOGW(TAG, "downloading %lld bytes into %s", (long long)len, target->label);
        health_long_job(true);
        int64_t got = 0;
        int last_logged = -10;
        while (1) {
            uint8_t *buf = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!buf) buf = malloc(CHUNK);
            if (!buf) { err = "out of memory"; break; }
            int r = 0;   /* fill the whole chunk (reads can be short) */
            while (r < CHUNK) {
                int k = esp_http_client_read(h, (char *)buf + r, CHUNK - r);
                if (k <= 0) break;
                r += k;
            }
            if (r == 0) {
                free(buf);
                if (!esp_http_client_is_complete_data_received(h)) err = "connection lost during download";
                break;
            }
            if (!writing) {
                if ((err = check_image((const char *)buf, r, job->allow_other, &new_desc))) { free(buf); break; }
                s_wtarget = target;
                xQueueReset(s_chunks);
                if (xTaskCreate(writer_task, "ota_write", 4096, NULL, 5, NULL) != pdPASS) { free(buf); err = "no memory for the writer"; break; }
                writing = true;
            }
            if (got + r > (int64_t)target->size) { free(buf); err = "image too big for the OTA slot"; break; }
            chunk_t ch = {buf, r};
            xQueueSend(s_chunks, &ch, portMAX_DELAY);
            got += r;
            if (len > 0) s_progress = (int)(got * 100 / len);
            if (s_progress - last_logged >= 10) { last_logged = s_progress; ESP_LOGI(TAG, "%d%%", s_progress); }
            if (r < CHUNK && esp_http_client_is_complete_data_received(h)) break;
        }
        if (!err && !writing) err = "empty file";
        if (writing) {
            chunk_t end = {NULL, err ? -1 : 0};
            xQueueSend(s_chunks, &end, portMAX_DELAY);
            xSemaphoreTake(s_wdone, portMAX_DELAY);
            if (!err) err = s_werr;
        }
        health_long_job(false);
    }
    if (h) { esp_http_client_close(h); esp_http_client_cleanup(h); }
    free(job->url);
    free(job);
    s_progress = -1;
    if (err) {
        if (err != s_url_state) snprintf(s_url_state, sizeof(s_url_state), "%s", err);
        ESP_LOGE(TAG, "update from the link failed: %s", s_url_state);
        s_busy = false;
    } else {
        snprintf(s_url_state, sizeof(s_url_state), "installed %s, rebooting", new_desc.version);
        ESP_LOGW(TAG, "update to %s %s written, rebooting", new_desc.project_name, new_desc.version);
        health_stop_watch();   /* rapture turns the ULP watchdog on again at boot */
        vTaskDelay(pdMS_TO_TICKS(1500));   /* time for the reply / status to go out */
        esp_restart();
    }
    vTaskDeleteWithCaps(NULL);
}

const char *ota_from_url(const char *url, bool allow_other)
{
    if (!url || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))) return "url: http(s)://... required";
    if (s_busy) return "update already running";
    url_job_t *job = calloc(1, sizeof(*job));
    if (job) job->url = strdup(url);
    if (!job || !job->url) { if (job) free(job); return "out of memory"; }
    job->allow_other = allow_other;
    s_busy = true;
    s_progress = 0;
    snprintf(s_url_state, sizeof(s_url_state), "downloading");
    /* TLS + HTTP need a big stack: in PSRAM where there is some */
    if (xTaskCreateWithCaps(url_task, "ota_url", 8192, job, 4, NULL, MALLOC_CAP_SPIRAM) != pdPASS &&
        xTaskCreateWithCaps(url_task, "ota_url", 8192, job, 4, NULL, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
        s_busy = false;
        s_progress = -1;
        free(job->url);
        free(job);
        snprintf(s_url_state, sizeof(s_url_state), "no memory for the download task");
        return s_url_state;
    }
    return NULL;
}

void ota_register(httpd_handle_t srv)
{
    httpd_uri_t u = {.uri = "/ota", .method = HTTP_POST, .handler = h_ota};
    httpd_register_uri_handler(srv, &u);
}

/* ------------------------------------------------------------------ health check */

static void health_task(void *arg)
{
    int64_t start = esp_timer_get_time();
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int64_t up = esp_timer_get_time() - start;
        net_info_t ni;
        net_get_info(&ni);
        bool wifi_ok = ni.sta_connected || settings_get()->net_count == 0;

        if (up > 10LL * 1000 * 1000 && wifi_ok) {
            esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGW(TAG, "new firmware confirmed%s", ni.sta_connected ? ", Wi-Fi up" : "");
            break;
        }
        if (up > HEALTH_TIMEOUT_US) {
            ESP_LOGE(TAG, "new firmware is not healthy (Wi-Fi %s): rolling back", wifi_ok ? "ok" : "down");
            esp_ota_mark_app_invalid_rollback_and_reboot();
        }
    }
    vTaskDelete(NULL);
}

void ota_mark_valid_when_healthy(void)
{
    esp_ota_img_states_t state;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "first boot of new firmware: checking health before confirming");
        xTaskCreate(health_task, "ota_health", 3072, NULL, 3, NULL);
    }
}

/* The other slot holds the program from before the last update (until the next
 * update overwrites it). NULL when it is empty, broken or not rapture. */
static const esp_partition_t *other_slot(esp_app_desc_t *d)
{
    const esp_partition_t *o = esp_ota_get_next_update_partition(NULL);
    if (!o || esp_ota_get_partition_description(o, d) != ESP_OK) return NULL;
    if (strcmp(d->project_name, esp_app_get_description()->project_name)) return NULL;
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(o, &st) == ESP_OK &&
        (st == ESP_OTA_IMG_INVALID || st == ESP_OTA_IMG_ABORTED)) return NULL;
    return o;
}

const char *ota_rollback(void)
{
    if (s_busy) return "update running";
    esp_app_desc_t d;
    const esp_partition_t *o = other_slot(&d);
    if (!o) return "no previous firmware in the other slot";
    /* checks the image; the old program then boots on probation: if it does not get
     * Wi-Fi in time, the bootloader returns to this one */
    if (esp_ota_set_boot_partition(o) != ESP_OK) return "previous firmware is damaged";
    ESP_LOGW(TAG, "rollback to %s %s (%s), rebooting", d.version, o->label, d.date);
    health_stop_watch();
    xTaskCreate(reboot_task, "ota_reboot", 2048, NULL, 5, NULL);
    return NULL;
}

void ota_info_json(cJSON *parent)
{
    cJSON *o = cJSON_AddObjectToObject(parent, "ota");
    const esp_partition_t *running = esp_ota_get_running_partition();
    cJSON_AddStringToObject(o, "partition", running ? running->label : "?");
    esp_ota_img_states_t state;
    const char *st = "valid";
    if (running && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        st = "pending_verify";
    }
    cJSON_AddStringToObject(o, "state", st);
    /* a failed update leaves the other slot marked invalid */
    const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
    cJSON_AddBoolToObject(o, "last_update_rolled_back", bad != NULL);
    cJSON_AddNumberToObject(o, "progress", s_progress);
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    cJSON_AddNumberToObject(o, "max_size", next ? next->size : 0);
    esp_app_desc_t d;
    if (other_slot(&d)) cJSON_AddStringToObject(o, "previous", d.version);   /* ota_rollback goes back to it */
    if (s_url_state[0]) cJSON_AddStringToObject(o, "url_state", s_url_state);   /* last ota_url */
}
