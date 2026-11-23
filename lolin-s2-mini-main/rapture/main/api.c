/*
 * JSON API of the modular firmware (same protocol over HTTP POST /api, the USB
 * port and the WebSocket): {"id":1,"cmd":"...", ...} -> {"id":1,"ok":true,"data":...}
 *
 * Preset:   get_preset, set_preset {preset}, patch_preset {pins|signals|images|name...},
 *           get_hw (board pins, what each can do, limits, effect list, modules_ref)
 *           mod_catalog {off, len} (module catalog text, in slices)
 * Signals:  set_signal {sig, value}
 * LEDs:     led {pin, fx|effect object, seg:[from,len], hold_ms}, led_pixels {pin, from, px:"rrggbb..", hold_ms},
 *           led_clear {pin}, led_frame {pin}
 * Common:   ping, info, status, net_live, get_display/set_display/display_wake/get_screen,
 *           set_time, set_name, wifi_*, factory_reset, reboot, ota_rollback, ota_url, bootloader, stall,
 *           flash_read {off, len} (raw flash in base64, for a backup of the whole memory)
 * Remote:   get_cloud, set_cloud {host, port, user, pass, backup:{...}} (MQTT brokers, see cloud.h)
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "health.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "mbedtls/base64.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/soc_caps.h"
#include "api.h"
#include "ble.h"
#include "board.h"
#include "cfg.h"
#include "clock.h"
#include "cloud.h"
#include "display.h"
#include "fx.h"
#include "io.h"
#include "mod.h"
#include "mod_impl.h"
#include "inverter.h"
#include "migrate.h"
#include "net.h"
#include "ota.h"
#include "serial_api.h"
#include "settings.h"
#include "sig.h"
#include "tg.h"

static const char *TAG = "api";
static SemaphoreHandle_t s_lock;

static cJSON *status_json(void)
{
    static uint32_t boot;
    if (!boot) boot = esp_random() | 1;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "preset", cfg_name());
    /* change counters: another app (or the board itself) changed something */
    cJSON *rev = cJSON_AddObjectToObject(o, "rev");
    cJSON_AddNumberToObject(rev, "boot", boot);
    cJSON_AddNumberToObject(rev, "cfg", cfg_rev());
    cJSON_AddNumberToObject(rev, "set", settings_rev());
    cJSON_AddItemToObject(rev, "parts", cfg_parts_json());
    cJSON_AddItemToObject(o, "signals", sig_json());
    cJSON_AddItemToObject(o, "modules", mod_status_json());
    cJSON_AddItemToObject(o, "pins", io_state_json());
    cJSON_AddNumberToObject(o, "time", clock_valid() ? (double)time(NULL) : 0);
    cJSON_AddNumberToObject(o, "usb", serial_api_usb_state());
    cJSON_AddBoolToObject(o, "screen_on", display_is_on());
    cJSON_AddNumberToObject(o, "main_uptime_ms", (double)(esp_timer_get_time() / 1000));
    return o;
}

static const char *reset_reason_str(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:   return "power_on";
    case ESP_RST_EXT:       return "external";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "int_wdt";
    case ESP_RST_TASK_WDT:  return "task_wdt";
    case ESP_RST_WDT:       return "wdt";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT:  return "brownout";
    case ESP_RST_USB:       return "usb";
    default:                return "other";
    }
}

static cJSON *info_json(void)
{
    settings_t *s = settings_get();
    net_info_t ni;
    net_get_info(&ni);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", device_id());
    cJSON_AddStringToObject(o, "name", s->name);
    cJSON_AddStringToObject(o, "model", FW_MODEL);
    cJSON_AddStringToObject(o, "fw", FW_VERSION);
    cJSON_AddStringToObject(o, "project", esp_app_get_description()->project_name);
    cJSON_AddStringToObject(o, "idf", esp_get_idf_version());
    cJSON_AddStringToObject(o, "build", esp_app_get_description()->time);
    cJSON_AddStringToObject(o, "reset_reason", reset_reason_str(esp_reset_reason()));
    cJSON_AddNumberToObject(o, "free_heap", heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    cJSON_AddNumberToObject(o, "free_internal", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "min_internal", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "max_block", heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));
    cJSON *w = cJSON_AddObjectToObject(o, "wifi");
    cJSON_AddBoolToObject(w, "configured", s->net_count > 0);
    cJSON_AddStringToObject(w, "ssid", ni.cur_ssid);
    cJSON_AddNumberToObject(w, "max_saved", WIFI_MAX_NETS);
    cJSON *saved = cJSON_AddArrayToObject(w, "saved");
    for (uint32_t i = 0; i < s->net_count; i++) {
        cJSON *n = cJSON_CreateObject();
        cJSON_AddStringToObject(n, "ssid", s->nets[i].ssid);
        cJSON_AddBoolToObject(n, "secure", s->nets[i].pass[0] != 0);   /* passwords never leave the device */
        cJSON_AddItemToArray(saved, n);
    }
    cJSON_AddBoolToObject(w, "connected", ni.sta_connected);
    cJSON_AddStringToObject(w, "ip", ni.sta_ip);
    cJSON_AddNumberToObject(w, "rssi", ni.rssi);
    cJSON_AddNumberToObject(w, "quality", net_quality(ni.rssi));
    cJSON_AddNumberToObject(w, "internet", net_internet_state());
    cJSON_AddBoolToObject(w, "ap_active", ni.ap_active);
    cJSON_AddStringToObject(w, "ap_ssid", ni.ap_ssid);
    cJSON_AddStringToObject(w, "ap_ip", "192.168.4.1");
    cJSON_AddStringToObject(w, "mdns", ni.hostname);
    /* Bluetooth LE link (S3, C3, C6): advertised under the id, see ble.c */
    cJSON *b = cJSON_AddObjectToObject(o, "ble");
    cJSON_AddBoolToObject(b, "available", ble_available());
    cJSON_AddBoolToObject(b, "connected", ble_connected());
    cJSON_AddStringToObject(o, "date", esp_app_get_description()->date);
    ota_info_json(o);
    cJSON_AddItemToObject(o, "health", health_json());
    cJSON_AddItemToObject(o, "cloud", cloud_status_json());
    return o;
}

static bool get_u32(cJSON *req, const char *key, uint32_t *out)
{
    cJSON *v = cJSON_GetObjectItem(req, key);
    if (!cJSON_IsNumber(v) || v->valuedouble < 0 || v->valuedouble > 4294967295.0) return false;
    *out = (uint32_t)v->valuedouble;
    return true;
}

/* Busy-loop at top priority to simulate a hung main CPU (test). */
static void stall_task(void *arg)
{
    uint32_t ms = (uint32_t)(uintptr_t)arg;
    ESP_LOGW(TAG, "main CPU stall for %u ms: everything freezes, outputs stay", (unsigned)ms);
    int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < end) { }
    ESP_LOGW(TAG, "main CPU stall finished");
    vTaskDelete(NULL);
}

static void factory_reset_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(400));   /* let the reply go out */
    settings_factory_reset((bool)(uintptr_t)arg);
    esp_restart();
}

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

static void bootloader_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(300));   /* let the reply go out first */
    serial_api_reboot_to_bootloader();
}

/* ------------------------------------------------------------------ hardware facts */

static bool r_any(int g) { return board_pin_exists(g) && !board_reserved_reason(g); }
static bool r_in(int g) { return (board_pin_exists(g) && g == board_boot_pin()) || r_any(g); }
static bool r_out(int g)
{
    if (board_pin_input_only(g)) return false;
    return r_any(g);
}
static bool r_adc(int g) { return r_any(g) && board_pin_adc(g) > 0; }
static bool r_ulp(int g) { return r_any(g) && board_pin_is_rtc(g); }
static bool r_touch(int g)
{
#if SOC_TOUCH_SENSOR_SUPPORTED && !CONFIG_IDF_TARGET_ESP32
    return r_any(g) && g >= 1 && g <= 14;
#else
    return false;   /* no capacitive touch on C3 / C6 */
#endif
}
static bool r_adc1(int g) { return r_any(g) && board_pin_adc(g) == 1; }

static void add_role(cJSON *roles, const char *k, bool (*ok)(int))
{
    cJSON *a = cJSON_AddArrayToObject(roles, k);
    for (int g = 0; g <= 48; g++) if (ok(g)) cJSON_AddItemToArray(a, cJSON_CreateNumber(g));
}

static cJSON *hw_json(void)
{
    cJSON *used = cJSON_CreateArray();
    const cfg_t *c = cfg_get();
    for (int i = 0; c && i < c->npins; i++) {
        const pin_cfg_t *p = &c->pins[i];
        static const char *const part[PIN_TYPES][3] = {
            {""}, {""}, {""}, {"R", "G", "B"}, {""}, {""}, {"SDA", "SCL"}, {"TX", "RX"}};
        for (int k = 0; k < p->ngpio; k++) {
            char label[72];
            const char *pt = k < 3 ? part[p->type][k] : NULL;
            if (p->type == PIN_UART && k >= 2) pt = p->gpio[k] == p->rts ? "RTS" : "CTS";
            snprintf(label, sizeof(label), "%s%s%s", p->label[0] ? p->label : pin_type_str(p->type),
                     pt && pt[0] ? " " : "", pt ? pt : "");
            board_add_use(used, p->gpio[k] == 0 ? -1 : p->gpio[k], pin_type_str(p->type), label);
        }
    }
    for (int i = 0; c && i < c->nmods; i++) {   /* pins the modules drive themselves */
        int g[8];
        int n = mod_owned_gpios(&c->mods[i], g, 8);
        for (int k = 0; k < n; k++) board_add_use(used, g[k], "module", c->mods[i].name);
    }
    cJSON *o = board_pins_json(used);
    cJSON *roles = cJSON_AddObjectToObject(o, "roles");
    add_role(roles, "in", r_in);
    add_role(roles, "out", r_out);
    add_role(roles, "pwm", r_out);
    add_role(roles, "rgb", r_out);
    add_role(roles, "ws2812", r_out);
    add_role(roles, "adc", r_adc);
    add_role(roles, "i2c", r_out);
    add_role(roles, "uart", r_out);
    add_role(roles, "ulp", r_ulp);
    add_role(roles, "rtc", r_ulp);       /* deep sleep wake-up, held through sleep */
    add_role(roles, "touch", r_touch);   /* capacitive touch */
    add_role(roles, "adc1", r_adc1);     /* ADC1: works while Wi-Fi is on */
    cJSON *lim = cJSON_AddObjectToObject(o, "limits");
    cJSON_AddNumberToObject(lim, "pins", CFG_MAX_PINS);
    cJSON_AddNumberToObject(lim, "signals", CFG_MAX_SIGNALS);
    cJSON_AddNumberToObject(lim, "binds_per_signal", CFG_MAX_BINDS);
    cJSON_AddNumberToObject(lim, "images", CFG_MAX_IMAGES);
    cJSON_AddNumberToObject(lim, "strips", CFG_MAX_STRIPS);
    cJSON_AddNumberToObject(lim, "pwm_channels", CFG_MAX_LEDC);
    cJSON_AddNumberToObject(lim, "leds_per_strip", CFG_MAX_LEDS);
    cJSON_AddItemToObject(o, "effects", fx_list_json());
    /* the catalog itself comes in slices: cmd mod_catalog */
    cJSON *mr = cJSON_AddObjectToObject(o, "modules_ref");
    cJSON_AddNumberToObject(mr, "size", mod_catalog_size());
    const uint8_t *sha = esp_app_get_description()->app_elf_sha256;
    char id[17];
    for (int i = 0; i < 8; i++) snprintf(id + 2 * i, 3, "%02x", sha[i]);
    cJSON_AddStringToObject(mr, "id", id);
    return o;
}

/* pin by GPIO number in the request ("pin": 18) */
static int req_pin(cJSON *req)
{
    cJSON *p = cJSON_GetObjectItem(req, "pin");
    return cJSON_IsNumber(p) ? cfg_pin_index((int)p->valuedouble) : -1;
}

static int hexv(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

/* ------------------------------------------------------------------ display */

static const char *const s_disp_ids[DISP_COUNT] = {"name", "conn", "ip", "time", "signals", "wifi"};

static cJSON *display_json(void)
{
    const display_cfg_t *c = &settings_get()->display;
    cJSON *o = cJSON_CreateObject();
    cJSON *items = cJSON_AddArrayToObject(o, "items");
    for (int i = 0; i < DISP_COUNT; i++) {
        if (c->items & (1u << i)) cJSON_AddItemToArray(items, cJSON_CreateString(s_disp_ids[i]));
    }
    cJSON *all = cJSON_AddArrayToObject(o, "all_items");
    for (int i = 0; i < DISP_COUNT; i++) cJSON_AddItemToArray(all, cJSON_CreateString(s_disp_ids[i]));
    cJSON_AddNumberToObject(o, "timeout_s", c->timeout_s);
    cJSON_AddNumberToObject(o, "contrast", c->contrast);
    cJSON_AddNumberToObject(o, "page_s", c->page_s ? c->page_s : 4);
    cJSON_AddNumberToObject(o, "dim_s", c->dim_s);
    cJSON_AddNumberToObject(o, "dim_level", c->dim_level);
    cJSON_AddBoolToObject(o, "wake_on_change", c->wake_on_change != 0);
    cJSON_AddStringToObject(o, "wake_on", c->wake_on_change == WAKE_SWITCH ? "switch" : c->wake_on_change ? "any" : "off");
    cJSON_AddNumberToObject(o, "tz_offset_min", c->tz_offset_min);
    cJSON_AddBoolToObject(o, "screen_on", display_is_on());
    cJSON_AddBoolToObject(o, "found", display_oled_found());
    return o;
}

/* names[] -> bit mask; false if an unknown name is given */
static bool parse_names(cJSON *arr, const char *const *names, int count, uint32_t *mask)
{
    if (!cJSON_IsArray(arr)) return true;   /* not given: keep */
    uint32_t m = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        int found = -1;
        for (int i = 0; i < count; i++) {
            if (cJSON_IsString(it) && !strcmp(it->valuestring, names[i])) found = i;
        }
        if (found < 0) return false;
        m |= 1u << found;
    }
    *mask = m;
    return true;
}

/* ------------------------------------------------------------------ dispatch */

static cJSON *dispatch(const char *cmd, cJSON *req, const char **err)
{
    settings_t *s = settings_get();

    if (!strcmp(cmd, "ping"))       return cJSON_CreateString("pong");
    if (!strcmp(cmd, "info"))       return info_json();
    if (!strcmp(cmd, "status"))     return status_json();
    if (!strcmp(cmd, "net_live")) {
        uint32_t n = 120;
        get_u32(req, "samples", &n);
        return net_live_json((int)n);
    }

    /* ---- preset */
    /* get_preset {parts: ["pins", "module:boiler", ...]}: only those parts */
    if (!strcmp(cmd, "get_preset")) {
        cJSON *parts = cJSON_GetObjectItem(req, "parts");
        return cJSON_IsArray(parts) ? cfg_parts_get(parts) : cfg_json();
    }
    /* mod_set {module, params:{...}}: new settings for one module, only it restarts */
    if (!strcmp(cmd, "mod_set")) {
        cJSON *m = cJSON_GetObjectItem(req, "module");
        if (!cJSON_IsString(m)) { *err = "module required"; return NULL; }
        const char *e = cfg_module_set(m->valuestring, cJSON_GetObjectItem(req, "params"));
        if (e) { *err = e; return NULL; }
        return cfg_parts_json();
    }
    if (!strcmp(cmd, "get_hw"))     return hw_json();
    if (!strcmp(cmd, "clear_hang")) { health_clear(); return cJSON_CreateString("ok"); }
    if (!strcmp(cmd, "mod_catalog")) {
        uint32_t off = 0, len = 3072;
        get_u32(req, "off", &off);
        get_u32(req, "len", &len);
        if (len < 256) len = 256;
        if (len > 4096) len = 4096;
        char *buf = malloc(len + 1);
        if (!buf) { *err = "no memory"; return NULL; }
        size_t n = mod_catalog_read(buf, off, len);
        buf[n] = 0;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "off", off);
        cJSON_AddNumberToObject(o, "size", mod_catalog_size());
        cJSON_AddStringToObject(o, "text", buf);
        free(buf);
        return o;
    }
    if (!strcmp(cmd, "set_preset")) {
        const char *e = cfg_set_json(cJSON_GetObjectItem(req, "preset"), true);
        if (e) { *err = e; return NULL; }
        display_config_changed();
        return cfg_json();
    }
    /* migrate {from: "pump_controller" | "zap_wizzarding"}: rebuild the preset from the old
     * program's settings still kept in NVS (replaces the current preset) */
    if (!strcmp(cmd, "migrate")) {
        cJSON *f = cJSON_GetObjectItem(req, "from");
        if (!cJSON_IsString(f)) { *err = "from: pump_controller / zap_wizzarding"; return NULL; }
        uint8_t manual[8];
        bool zap = false;
        cJSON *p = migrate_from(f->valuestring, manual, &zap);
        if (!p) { *err = "no settings of that program on this board"; return NULL; }
        if (zap) migrate_seed_channels(manual);
        const char *e = cfg_set_json(p, true);
        cJSON_Delete(p);
        if (e) { *err = e; return NULL; }
        display_config_changed();
        return cfg_json();
    }
    if (!strcmp(cmd, "patch_preset")) {
        const char *e = cfg_patch(req, true);
        if (e) { *err = e; return NULL; }
        display_config_changed();
        return cfg_json();
    }

    /* ---- signals */
    if (!strcmp(cmd, "set_signal")) {
        cJSON *id = cJSON_GetObjectItem(req, "sig"), *v = cJSON_GetObjectItem(req, "value");
        if (!cJSON_IsString(id)) { *err = "sig (signal id) required"; return NULL; }
        float val = cJSON_IsBool(v) ? (cJSON_IsTrue(v) ? 1 : 0) : cJSON_IsNumber(v) ? (float)v->valuedouble : NAN;
        if (isnan(val)) { *err = "value: number or true/false"; return NULL; }
        const char *e = sig_set(id->valuestring, val);
        if (e) { *err = e; return NULL; }
        return cJSON_CreateString("ok");
    }

    /* ---- modules: mod {module, action, ...args} */
    if (!strcmp(cmd, "mod")) {
        cJSON *m = cJSON_GetObjectItem(req, "module"), *a = cJSON_GetObjectItem(req, "action");
        if (!cJSON_IsString(m) || !cJSON_IsString(a)) { *err = "module and action required"; return NULL; }
        cJSON *reply = NULL;
        const char *e = mod_cmd(m->valuestring, a->valuestring, req, &reply);
        if (e) { cJSON_Delete(reply); *err = e; return NULL; }
        if (reply) return reply;
        return mod_status_json();
    }

    /* ---- LEDs (live, not saved: save an effect into the preset to keep it) */
    if (!strcmp(cmd, "led")) {
        int pin = req_pin(req);
        fx_t f;
        cJSON *fx = cJSON_GetObjectItem(req, "fx");
        const char *e = fx ? fx_parse(fx, &f) : "fx required";
        if (e) { *err = e; return NULL; }
        int from = 0, len = 0;
        cJSON *seg = cJSON_GetObjectItem(req, "seg");
        if (cJSON_IsArray(seg) && cJSON_GetArraySize(seg) == 2) {
            from = (int)cJSON_GetArrayItem(seg, 0)->valuedouble;
            len = (int)cJSON_GetArrayItem(seg, 1)->valuedouble;
        }
        uint32_t hold = 0;
        get_u32(req, "hold_ms", &hold);
        e = fx_live(pin, &f, from, len, hold);
        if (e) { *err = e; return NULL; }
        return cJSON_CreateString("ok");
    }
    if (!strcmp(cmd, "led_pixels")) {
        int pin = req_pin(req);
        cJSON *px = cJSON_GetObjectItem(req, "px");
        if (!cJSON_IsString(px) || strlen(px->valuestring) % 6) { *err = "px: hex rrggbb per LED"; return NULL; }
        size_t n = strlen(px->valuestring) / 6;
        uint8_t *buf = malloc(n * 3 + 1);
        if (!buf) { *err = "no memory"; return NULL; }
        for (size_t i = 0; i < n * 3; i++) {
            int a = hexv(px->valuestring[2 * i]), b = hexv(px->valuestring[2 * i + 1]);
            if (a < 0 || b < 0) { free(buf); *err = "px: bad hex"; return NULL; }
            buf[i] = (uint8_t)(a << 4 | b);
        }
        uint32_t from = 0, hold = 0;
        get_u32(req, "from", &from);
        get_u32(req, "hold_ms", &hold);
        const char *e = fx_pixels(pin, (int)from, buf, n, hold);
        free(buf);
        if (e) { *err = e; return NULL; }
        return cJSON_CreateString("ok");
    }
    if (!strcmp(cmd, "led_clear")) {
        const char *e = fx_clear(req_pin(req));
        if (e) { *err = e; return NULL; }
        return cJSON_CreateString("ok");
    }
    if (!strcmp(cmd, "led_frame")) {
        cJSON *f = fx_frame_json(req_pin(req));
        if (!f) { *err = "not a LED strip"; return NULL; }
        return f;
    }

    /* ---- screen */
    if (!strcmp(cmd, "get_display")) return display_json();
    if (!strcmp(cmd, "set_display")) {
        display_cfg_t c = s->display;
        if (!parse_names(cJSON_GetObjectItem(req, "items"), s_disp_ids, DISP_COUNT, &c.items)) { *err = "unknown item"; return NULL; }
        uint32_t v;
        if (get_u32(req, "timeout_s", &v)) c.timeout_s = v > 86400 ? 86400 : v;
        if (get_u32(req, "contrast", &v)) c.contrast = v > 255 ? 255 : v;
        if (get_u32(req, "page_s", &v)) c.page_s = v < 1 ? 1 : v > 600 ? 600 : v;
        if (get_u32(req, "dim_s", &v)) c.dim_s = v > 86400 ? 86400 : v;
        if (get_u32(req, "dim_level", &v)) c.dim_level = v > 255 ? 255 : v;
        cJSON *w = cJSON_GetObjectItem(req, "wake_on_change");
        if (cJSON_IsBool(w)) c.wake_on_change = cJSON_IsTrue(w);
        /* wake_on: "any" shown signal changes / "switch" = only on-off ones flip / "off" */
        cJSON *wo = cJSON_GetObjectItem(req, "wake_on");
        if (cJSON_IsString(wo)) {
            if (!strcmp(wo->valuestring, "any")) c.wake_on_change = WAKE_ANY;
            else if (!strcmp(wo->valuestring, "switch")) c.wake_on_change = WAKE_SWITCH;
            else if (!strcmp(wo->valuestring, "off")) c.wake_on_change = 0;
            else { *err = "wake_on: any / switch / off"; return NULL; }
        }
        s->display = c;
        settings_save();
        display_config_changed();
        return display_json();
    }
    if (!strcmp(cmd, "display_wake")) {
        display_wake();
        return cJSON_CreateString("screen on");
    }
    /* the screen as text (Telegram bot of another board asks this) */
    if (!strcmp(cmd, "screen_text")) {
        cJSON *o = cJSON_CreateObject();
        char *t = malloc(1600);
        if (t) display_text(t, 1600);
        cJSON_AddStringToObject(o, "name", s->name);
        cJSON_AddStringToObject(o, "text", t ? t : "");
        free(t);
        return o;
    }
    /* Telegram bot: set_telegram {token} ("" = off); the token is never sent back */
    if (!strcmp(cmd, "get_telegram")) return tg_status_json();
    /* logs {lines}: the last log lines (also over Wi-Fi) */
    if (!strcmp(cmd, "logs")) {
        char (*lines)[100] = malloc(24 * 100);
        if (!lines) { *err = "no memory"; return NULL; }
        uint32_t want = 24;
        get_u32(req, "lines", &want);
        int n = serial_api_last_logs(lines, want > 24 ? 24 : (int)want);
        cJSON *a = cJSON_CreateArray();
        for (int i = 0; i < n; i++) cJSON_AddItemToArray(a, cJSON_CreateString(lines[i]));
        free(lines);
        return a;
    }
    /* sig_get {ids:[...]}: values for another board's "remote" module -> {id:{v, on}} */
    if (!strcmp(cmd, "sig_get")) {
        cJSON *ids = cJSON_GetObjectItem(req, "ids"), *it, *o = cJSON_CreateObject();
        cJSON_ArrayForEach(it, ids) {
            int i = cJSON_IsString(it) ? cfg_signal_index(it->valuestring) : -1;
            if (i < 0 || cJSON_GetObjectItem(o, it->valuestring)) continue;
            cJSON *v = cJSON_AddObjectToObject(o, it->valuestring);
            cJSON_AddNumberToObject(v, "v", round((double)sig_value(i) * 1000) / 1000);
            cJSON_AddBoolToObject(v, "on", sig_on(i));
            if (inv_sig_is_packet(i)) {   /* raw inverter frames for the other board */
                char *p = malloc(INV_PKT_TEXT_MAX);
                if (p && inv_packet_text(p, INV_PKT_TEXT_MAX)) cJSON_AddStringToObject(v, "pkt", p);
                free(p);
            }
        }
        return o;
    }
    /* Remote access: set_cloud {host, port, user, pass} (host "" = off, no pass = keep it) */
    if (!strcmp(cmd, "get_cloud")) return cloud_status_json();
    if (!strcmp(cmd, "set_cloud")) {
        cJSON *h = cJSON_GetObjectItem(req, "host");
        cJSON *p = cJSON_GetObjectItem(req, "port");
        cJSON *u = cJSON_GetObjectItem(req, "user");
        cJSON *pw = cJSON_GetObjectItem(req, "pass");
        cJSON *bk = cJSON_GetObjectItem(req, "backup");
        if (!cJSON_IsString(h) && !cJSON_IsObject(bk)) { *err = "host required (\"\" = off)"; return NULL; }
        const char *e = NULL;
        if (cJSON_IsString(h)) {
            e = cloud_set(h->valuestring, cJSON_IsNumber(p) ? p->valueint : 8883,
                          cJSON_IsString(u) ? u->valuestring : "",
                          cJSON_IsString(pw) ? pw->valuestring : NULL);
        }
        if (!e && cJSON_IsObject(bk)) {   /* {"backup": {host, port, user, pass}}, host "" = none */
            cJSON *bh = cJSON_GetObjectItem(bk, "host"), *bp = cJSON_GetObjectItem(bk, "port");
            cJSON *bu = cJSON_GetObjectItem(bk, "user"), *bw = cJSON_GetObjectItem(bk, "pass");
            e = cloud_set_backup(cJSON_IsString(bh) ? bh->valuestring : "", cJSON_IsNumber(bp) ? bp->valueint : 8883,
                                 cJSON_IsString(bu) ? bu->valuestring : "", cJSON_IsString(bw) ? bw->valuestring : NULL);
        }
        if (e) { *err = e; return NULL; }
        return cloud_status_json();
    }
    if (!strcmp(cmd, "set_telegram")) {
        cJSON *t = cJSON_GetObjectItem(req, "token");
        if (!cJSON_IsString(t)) { *err = "token required (\"\" = off)"; return NULL; }
        const char *e = tg_set_token(t->valuestring);
        if (e) { *err = e; return NULL; }
        return tg_status_json();
    }
    if (!strcmp(cmd, "get_screen")) {
        cJSON *o = cJSON_CreateObject();
        display_screen_json(o);
        return o;
    }
    /* set_time {epoch_ms, tz_offset_min}: the app sends its clock and time zone */
    if (!strcmp(cmd, "set_time")) {
        cJSON *e = cJSON_GetObjectItem(req, "epoch_ms");
        cJSON *tz = cJSON_GetObjectItem(req, "tz_offset_min");
        if (!cJSON_IsNumber(e) || e->valuedouble < 1.7e12) { *err = "epoch_ms required"; return NULL; }
        int32_t off = cJSON_IsNumber(tz) ? (int32_t)tz->valuedouble : s->display.tz_offset_min;
        if (off < -14 * 60 || off > 14 * 60) { *err = "bad tz_offset_min"; return NULL; }
        clock_set((int64_t)e->valuedouble, off);
        return cJSON_CreateNumber((double)time(NULL));
    }

    if (!strcmp(cmd, "set_name")) {
        cJSON *n = cJSON_GetObjectItem(req, "name");
        if (!cJSON_IsString(n) || !n->valuestring[0] || strlen(n->valuestring) >= sizeof(s->name)) {
            *err = "name must be 1..31 chars"; return NULL;
        }
        strcpy(s->name, n->valuestring);
        settings_save();
        net_update_name();
        return info_json();
    }

    if (!strcmp(cmd, "wifi_scan")) {
        cJSON *list = net_scan_json();
        if (!list) { *err = "scan_failed"; return NULL; }
        return list;
    }
    /* wifi_add {ssid, pass, connect?}: save (or update) a network.
     * wifi_set is the old single-network name: add + connect now. */
    if (!strcmp(cmd, "wifi_add") || !strcmp(cmd, "wifi_set")) {
        cJSON *ssid = cJSON_GetObjectItem(req, "ssid");
        cJSON *pass = cJSON_GetObjectItem(req, "pass");
        if (!cJSON_IsString(ssid) || !ssid->valuestring[0] || strlen(ssid->valuestring) > 32) {
            *err = "ssid must be 1..32 chars"; return NULL;
        }
        const char *p = cJSON_IsString(pass) ? pass->valuestring : "";
        size_t pl = strlen(p);
        if (pl != 0 && (pl < 8 || pl > 63)) { *err = "password must be 8..63 chars (or empty for an open network)"; return NULL; }
        if (!settings_wifi_add(ssid->valuestring, p)) { *err = "too many saved networks, remove one first"; return NULL; }
        settings_save();
        cJSON *c = cJSON_GetObjectItem(req, "connect");
        bool connect_now = !strcmp(cmd, "wifi_set") || cJSON_IsTrue(c);
        if (connect_now) net_connect_to(ssid->valuestring);
        else net_reconnect();
        return info_json();
    }
    if (!strcmp(cmd, "wifi_remove")) {
        cJSON *ssid = cJSON_GetObjectItem(req, "ssid");
        if (!cJSON_IsString(ssid) || !settings_wifi_remove(ssid->valuestring)) {
            *err = "no such saved network"; return NULL;
        }
        settings_save();
        net_reconnect();
        return info_json();
    }
    if (!strcmp(cmd, "wifi_connect")) {
        cJSON *ssid = cJSON_GetObjectItem(req, "ssid");
        if (!cJSON_IsString(ssid) || settings_wifi_find(ssid->valuestring) < 0) {
            *err = "no such saved network"; return NULL;
        }
        net_connect_to(ssid->valuestring);
        return info_json();
    }
    if (!strcmp(cmd, "wifi_forget")) {   /* remove all saved networks */
        s->net_count = 0;
        memset(s->nets, 0, sizeof(s->nets));
        settings_save();
        net_reconnect();
        return info_json();
    }

    /* factory_reset {keep_wifi=true}: erase settings + preset and reboot */
    if (!strcmp(cmd, "factory_reset")) {
        cJSON *kw = cJSON_GetObjectItem(req, "keep_wifi");
        bool keep = !cJSON_IsBool(kw) || cJSON_IsTrue(kw);
        xTaskCreate(factory_reset_task, "freset", 3072, (void *)(uintptr_t)keep, 5, NULL);
        return cJSON_CreateString(keep ? "settings erased, Wi-Fi kept, rebooting" : "settings and Wi-Fi erased, rebooting");
    }
    /* flash_read {off, len<=4096}: raw flash contents, for a whole-memory backup
     * made by the running program (no ROM download mode: the S2's ROM USB hangs
     * on long reads) -> {off, len, size, crc (CRC-32 LE of the bytes), b64} */
    if (!strcmp(cmd, "flash_read")) {
        uint32_t off = 0, len = 4096, size = 0;
        get_u32(req, "off", &off);
        get_u32(req, "len", &len);
        if (len < 1 || len > 4096) { *err = "len: 1..4096"; return NULL; }
        if (esp_flash_get_size(NULL, &size) != ESP_OK || !size) { *err = "flash size unknown"; return NULL; }
        if (off >= size) { *err = "off beyond the end of flash"; return NULL; }
        if (len > size - off) len = size - off;
        size_t b64n = 4 * ((len + 2) / 3) + 1, olen = 0;
        uint8_t *buf = malloc(len);
        unsigned char *b64 = malloc(b64n);
        esp_err_t e = buf && b64 ? esp_flash_read(NULL, buf, off, len) : ESP_ERR_NO_MEM;
        if (e == ESP_OK) e = mbedtls_base64_encode(b64, b64n, &olen, buf, len) ? ESP_FAIL : ESP_OK;
        cJSON *o = NULL;
        if (e == ESP_OK) {
            b64[olen] = 0;
            o = cJSON_CreateObject();
            cJSON_AddNumberToObject(o, "off", off);
            cJSON_AddNumberToObject(o, "len", len);
            cJSON_AddNumberToObject(o, "size", size);
            cJSON_AddNumberToObject(o, "crc", esp_rom_crc32_le(0, buf, len));
            cJSON_AddStringToObject(o, "b64", (const char *)b64);
        }
        free(buf);
        free(b64);
        if (!o) *err = e == ESP_ERR_NO_MEM ? "no memory" : "flash read failed";
        return o;
    }
    if (!strcmp(cmd, "reboot")) {
        xTaskCreate(reboot_task, "reboot", 2048, NULL, 5, NULL);
        return cJSON_CreateString("rebooting");
    }
    if (!strcmp(cmd, "ota_url")) {   /* {"url": "https://...bin", "allow_other": false}: the board downloads it */
        cJSON *u = cJSON_GetObjectItem(req, "url");
        const char *why = ota_from_url(cJSON_IsString(u) ? u->valuestring : NULL, cJSON_IsTrue(cJSON_GetObjectItem(req, "allow_other")));
        if (why) { *err = why; return NULL; }
        return cJSON_CreateString("downloading; progress in info.ota, the board reboots when done");
    }
    if (!strcmp(cmd, "ota_rollback")) {   /* back to the firmware before the last update */
        const char *why = ota_rollback();
        if (why) { *err = why; return NULL; }
        return cJSON_CreateString("rebooting into the previous firmware");
    }
    if (!strcmp(cmd, "bootloader")) {
        xTaskCreate(bootloader_task, "to_dl", 3072, NULL, 5, NULL);
        return cJSON_CreateString("rebooting into ROM download mode");
    }
    if (!strcmp(cmd, "stall")) {
        uint32_t ms = 5000;
        get_u32(req, "ms", &ms);
        if (ms > 30000) ms = 30000;
        xTaskCreate(stall_task, "stall", 2048, (void *)(uintptr_t)ms, configMAX_PRIORITIES - 1, NULL);
        return cJSON_CreateString("main CPU will freeze now");
    }

    *err = "unknown command";
    return NULL;
}

/* What the app asks again and again in the background: not logged, does not wake the screens */
static bool background_poll(const char *cmd)
{
    static const char *const POLLS[] = {
        "status", "info", "ping", "get_screen", "led_frame", "led_pixels", "net_live",
        "screen_text", "get_telegram", "get_cloud", "logs", "sig_get", "get_hw", "get_preset",
        "mod_catalog", "flash_read", NULL,
    };
    for (int i = 0; POLLS[i]; i++) if (!strcmp(cmd, POLLS[i])) return true;
    return false;
}

char *api_handle(const char *request, const char *transport)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }

    cJSON *reply = cJSON_CreateObject();
    cJSON *req = cJSON_Parse(request);
    if (!req || !cJSON_IsObject(req)) {
        cJSON_AddBoolToObject(reply, "ok", false);
        cJSON_AddStringToObject(reply, "error", "bad json");
    } else {
        cJSON *id = cJSON_GetObjectItem(req, "id");
        if (id) cJSON_AddItemToObject(reply, "id", cJSON_Duplicate(id, true));
        cJSON *cmd = cJSON_GetObjectItem(req, "cmd");
        if (!cJSON_IsString(cmd)) {
            cJSON_AddBoolToObject(reply, "ok", false);
            cJSON_AddStringToObject(reply, "error", "missing cmd");
        } else {
            const char *err = NULL;
            bool slow = !strcmp(cmd->valuestring, "wifi_scan");   /* touches only the Wi-Fi task */
            if (!slow) xSemaphoreTake(s_lock, portMAX_DELAY);
            cJSON *data = dispatch(cmd->valuestring, req, &err);
            if (!slow) xSemaphoreGive(s_lock);
            if (!background_poll(cmd->valuestring)) {
                ESP_LOGI(TAG, "[%s] %s -> %s", transport, cmd->valuestring, err ? err : "ok");
                display_wake();   /* someone did something with the board: screens bright */
            }
            cJSON_AddBoolToObject(reply, "ok", err == NULL);
            if (err) {
                cJSON_AddStringToObject(reply, "error", err);
                cJSON_Delete(data);
            } else if (data) {
                cJSON_AddItemToObject(reply, "data", data);
            }
        }
    }
    cJSON_Delete(req);
    char *out = cJSON_PrintUnformatted(reply);
    cJSON_Delete(reply);
    return out;
}
