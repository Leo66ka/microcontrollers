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

    /* The running firmware may still be checking itself after its own update; an
     * update arriving over Wi-Fi proves the network works, so confirm it first
     * (otherwise esp_ota_begin refuses while a rollback is pending). */
    esp_ota_img_states_t run_state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &run_state) == ESP_OK &&
        run_state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGW(TAG, "current firmware confirmed early (an update arrived over Wi-Fi)");
    }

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
            /* the first chunk holds the image header and the app description: check it is ours */
            const size_t desc_off = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
            if (r < (int)(desc_off + sizeof(esp_app_desc_t)) || (uint8_t)buf[0] != ESP_IMAGE_HEADER_MAGIC) {
                err = "not an ESP32 firmware image"; break;
            }
            const esp_image_header_t *ih = (const esp_image_header_t *)buf;
            if (ih->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) { err = "firmware is for another chip"; break; }
            memcpy(&new_desc, buf + desc_off, sizeof(new_desc));
            if (new_desc.magic_word != ESP_APP_DESC_MAGIC_WORD) { err = "image has no app description"; break; }
            const esp_app_desc_t *me = esp_app_get_description();
            if (strncmp(new_desc.project_name, me->project_name, sizeof(new_desc.project_name)) != 0 && !allow_other) {
                /* another program from the app's library: only on explicit request (/ota?allow_other=1) */
                err = "different program: confirm in the app to install it"; break;
            }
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
}
