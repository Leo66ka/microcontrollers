#include <string.h>
#include <stdlib.h>
#include "cJSON.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "api.h"
#include "net.h"
#include "serial_api.h"
#include "settings.h"
#include "zap.h"
#include "inverter.h"
#include "ota.h"
#include "clock.h"
#include "display.h"
#include <time.h>

static const char *TAG = "api";
static SemaphoreHandle_t s_lock;

/* ------------------------------------------------------------------ helpers */

static cJSON *status_json(void)
{
    cJSON *o = zap_status_json();   /* power + channels */
    cJSON_AddItemToObject(o, "inverter", inverter_status_json());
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
    cJSON_AddStringToObject(o, "date", esp_app_get_description()->date);
    ota_info_json(o);
    return o;
}

/* Checks the whole configuration with one change applied (field = value) before saving */
#define CANDIDATE(assign)                                              \
    do {                                                               \
        settings_t *cand_ = malloc(sizeof(settings_t));                \
        if (!cand_) { *err = "no memory"; return NULL; }               \
        *cand_ = *s;                                                   \
        cand_->assign;                                                 \
        const char *e_ = zap_pins_check(cand_);                        \
        free(cand_);                                                   \
        if (e_) { *err = e_; return NULL; }                            \
    } while (0)

static bool get_u32(cJSON *req, const char *key, uint32_t *out)
{
    cJSON *v = cJSON_GetObjectItem(req, key);
    if (!cJSON_IsNumber(v) || v->valuedouble < 0 || v->valuedouble > 4294967295.0) return false;
    *out = (uint32_t)v->valuedouble;
    return true;
}

/* Busy-loop at top priority to simulate a hung main CPU (Wi-Fi, HTTP, display
 * all freeze). Outputs stay as they are (held pins). */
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
    zap_release_outputs();   /* all channels off, pins released */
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

/* ------------------------------------------------------------------ display */

static const char *const s_disp_ids[DISP_COUNT] = {
    "name", "power", "conn", "ip", "time", "channels", "logs", "inverter",
};
/* drawing order on the screen (bit numbers) */
static const uint8_t s_disp_order[DISP_COUNT] = {0, 1, 7, 2, 3, 4, 5, 6};
static const char *const s_wake_ids[2] = {"channel", "shed"};

static cJSON *display_json(void)
{
    const display_cfg_t *c = &settings_get()->display;
    cJSON *o = cJSON_CreateObject();
    cJSON *items = cJSON_AddArrayToObject(o, "items");
    for (int i = 0; i < DISP_COUNT; i++) {
        if (c->items & (1u << i)) cJSON_AddItemToArray(items, cJSON_CreateString(s_disp_ids[i]));
    }
    cJSON *all = cJSON_AddArrayToObject(o, "all_items");
    for (int i = 0; i < DISP_COUNT; i++) cJSON_AddItemToArray(all, cJSON_CreateString(s_disp_ids[s_disp_order[i]]));
    cJSON_AddNumberToObject(o, "timeout_s", c->timeout_s);
    cJSON_AddNumberToObject(o, "contrast", c->contrast);
    cJSON_AddNumberToObject(o, "log_lines", c->log_lines);
    cJSON *wake = cJSON_AddArrayToObject(o, "wake");
    for (int i = 0; i < 2; i++) {
        if (c->wake & (1u << i)) cJSON_AddItemToArray(wake, cJSON_CreateString(s_wake_ids[i]));
    }
    cJSON_AddNumberToObject(o, "tz_offset_min", c->tz_offset_min);
    cJSON_AddBoolToObject(o, "screen_on", display_is_on());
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

/* Returns data object (may be NULL for "ok, nothing to return"), or sets *err. */
static cJSON *dispatch(const char *cmd, cJSON *req, const char **err)
{
    settings_t *s = settings_get();

    if (!strcmp(cmd, "ping"))       return cJSON_CreateString("pong");
    if (!strcmp(cmd, "info"))       return info_json();
    if (!strcmp(cmd, "net_live")) {
        uint32_t n = 120;
        get_u32(req, "samples", &n);
        return net_live_json((int)n);
    }
    if (!strcmp(cmd, "status"))     return status_json();
    if (!strcmp(cmd, "get_config")) return zap_config_json();

    /* set_channel {ch?, name, pin, active_low, priority, schedule{enabled,on,off}}: add or edit */
    if (!strcmp(cmd, "set_channel")) {
        int id = -1;
        /* "id" is the request id of the protocol: the channel number is "ch" */
        cJSON *jid = cJSON_GetObjectItem(req, "ch");
        if (cJSON_IsNumber(jid)) id = (int)jid->valuedouble;
        if (id < 0) {
            for (int i = 0; i < ZAP_MAX_CH && id < 0; i++) if (!s->ch[i].used) id = i;
            if (id < 0) { *err = "all 8 channels are used"; return NULL; }
        }
        if (id >= ZAP_MAX_CH) { *err = "bad channel id"; return NULL; }
        zap_ch_cfg_t c = s->ch[id];
        bool fresh = !c.used;
        if (fresh) memset(&c, 0, sizeof(c));
        cJSON *v;
        if (cJSON_IsString(v = cJSON_GetObjectItem(req, "name"))) {
            if (!v->valuestring[0] || strlen(v->valuestring) >= sizeof(c.name)) { *err = "name: 1..15 chars"; return NULL; }
            strcpy(c.name, v->valuestring);
        } else if (fresh) {
            snprintf(c.name, sizeof(c.name), "Channel %d", id + 1);
        }
        uint32_t u;
        if (get_u32(req, "pin", &u)) c.pin = (uint8_t)u;
        if (cJSON_IsBool(v = cJSON_GetObjectItem(req, "active_low"))) c.active_low = cJSON_IsTrue(v);
        if (cJSON_IsString(v = cJSON_GetObjectItem(req, "priority"))) {
            if (!strcmp(v->valuestring, "low")) c.priority = PRIO_LOW;
            else if (!strcmp(v->valuestring, "high")) c.priority = PRIO_HIGH;
            else if (!strcmp(v->valuestring, "absolute")) c.priority = PRIO_ABSOLUTE;
            else { *err = "priority: low / high / absolute"; return NULL; }
        }
        cJSON *sc = cJSON_GetObjectItem(req, "schedule");
        if (cJSON_IsObject(sc)) {
            if (cJSON_IsBool(v = cJSON_GetObjectItem(sc, "enabled"))) c.sched_on = cJSON_IsTrue(v);
            const char *keys[2] = {"on", "off"};
            uint16_t *dst[2] = {&c.on_min, &c.off_min};
            for (int k = 0; k < 2; k++) {
                if (!cJSON_IsString(v = cJSON_GetObjectItem(sc, keys[k]))) continue;
                unsigned hh, mm;
                if (sscanf(v->valuestring, "%u:%u", &hh, &mm) != 2 || hh > 23 || mm > 59) { *err = "time: HH:MM"; return NULL; }
                *dst[k] = (uint16_t)(hh * 60 + mm);
            }
        }
        c.used = 1;
        CANDIDATE(ch[id] = c);
        s->ch[id] = c;
        settings_save();
        zap_config_changed();
        return zap_config_json();
    }
    if (!strcmp(cmd, "delete_channel")) {
        uint32_t id;
        if (!get_u32(req, "ch", &id) || id >= ZAP_MAX_CH || !s->ch[id].used) { *err = "no such channel"; return NULL; }
        zap_switch((int)id, false);
        s->ch[id].used = 0;
        settings_save();
        zap_config_changed();
        return zap_config_json();
    }
    /* switch {ch, on}: manual on/off (cancels a timer; overrides the schedule until its next edge) */
    if (!strcmp(cmd, "switch")) {
        uint32_t id;
        cJSON *on = cJSON_GetObjectItem(req, "on");
        if (!get_u32(req, "ch", &id) || !cJSON_IsBool(on)) { *err = "ch and on required"; return NULL; }
        if (zap_switch((int)id, cJSON_IsTrue(on)) != ESP_OK) { *err = "no such channel"; return NULL; }
        return status_json();
    }
    /* timer {ch, seconds}: on for this long, then off; seconds = 0 cancels */
    if (!strcmp(cmd, "timer")) {
        uint32_t id, sec;
        if (!get_u32(req, "ch", &id) || !get_u32(req, "seconds", &sec)) { *err = "ch and seconds required"; return NULL; }
        if (zap_timer((int)id, sec) != ESP_OK) { *err = "no such channel"; return NULL; }
        return status_json();
    }
    /* set_power {adc_pin, divider, low_mv, high_mv, hyst_mv, delay_ms} */
    /* set_inverter {mode: off|uart|sim, tx_pin, rx_pin, poll, interval_ms, check_crc} */
    if (!strcmp(cmd, "set_inverter")) {
        inverter_cfg_t c = s->inverter;
        cJSON *v = cJSON_GetObjectItem(req, "mode");
        if (cJSON_IsString(v)) {
            if (!strcmp(v->valuestring, "off")) c.mode = INV_OFF;
            else if (!strcmp(v->valuestring, "uart")) c.mode = INV_UART;
            else if (!strcmp(v->valuestring, "sim")) c.mode = INV_SIM;
            else { *err = "mode: off / uart / sim"; return NULL; }
        }
        uint32_t u;
        if (get_u32(req, "tx_pin", &u)) c.tx_pin = u;
        if (get_u32(req, "rx_pin", &u)) c.rx_pin = u;
        if (get_u32(req, "interval_ms", &u)) c.interval_ms = u < 1000 ? 1000 : (u > 600000 ? 600000 : u);
        if (cJSON_IsBool(v = cJSON_GetObjectItem(req, "poll"))) c.poll = cJSON_IsTrue(v);
        if (cJSON_IsBool(v = cJSON_GetObjectItem(req, "check_crc"))) c.check_crc = cJSON_IsTrue(v);
        if (cJSON_IsBool(v = cJSON_GetObjectItem(req, "feed_grid"))) c.feed_grid = cJSON_IsTrue(v);
        if (get_u32(req, "rated_va", &u)) c.rated_va = u < 500 ? 500 : (u > 30000 ? 30000 : u);
        CANDIDATE(inverter = c);
        s->inverter = c;
        settings_save();
        inverter_config_changed();
        return zap_config_json();
    }
    /* set_inverter_sim {values: {pv_w: 1200, grid: false, bat_v: 52.4, out_w: null (auto), ...}, reset: true} */
    if (!strcmp(cmd, "set_inverter_sim")) {
        inverter_sim_t sim = s->inv_sim;
        cJSON *v = cJSON_GetObjectItem(req, "reset");
        if (cJSON_IsTrue(v)) sim.manual = 0;
        cJSON *vals = cJSON_GetObjectItem(req, "values");
        if (cJSON_IsObject(vals)) {
            const char *e = inverter_sim_from_json(&sim, vals);
            if (e) { *err = e; return NULL; }
        }
        s->inv_sim = sim;
        settings_save();
        inverter_sim_changed();
        vTaskDelay(pdMS_TO_TICKS(250));   /* the next simulated frame is ready */
        return zap_config_json();
    }
    if (!strcmp(cmd, "set_power")) {
        zap_power_cfg_t p = s->power;
        uint32_t u;
        if (get_u32(req, "adc_pin", &u)) {
            if (u > 10) { *err = "adc_pin: 0 (off) or GPIO1..10"; return NULL; }
            p.adc_pin = u;
        }
        cJSON *dv = cJSON_GetObjectItem(req, "divider");
        if (cJSON_IsNumber(dv)) {
            if (dv->valuedouble < 1 || dv->valuedouble > 100) { *err = "divider: 1..100"; return NULL; }
            p.divider_x1000 = (uint32_t)(dv->valuedouble * 1000 + 0.5);
        }
        get_u32(req, "low_mv", &p.low_mv);
        get_u32(req, "high_mv", &p.high_mv);
        get_u32(req, "hyst_mv", &p.hyst_mv);
        get_u32(req, "delay_ms", &p.delay_ms);
        cJSON *vs = cJSON_GetObjectItem(req, "volt_src");
        if (cJSON_IsString(vs)) p.volt_src = !strcmp(vs->valuestring, "inverter") ? 1 : 0;
        if (p.low_mv && p.high_mv && p.high_mv > p.low_mv) { *err = "high_mv must be below low_mv (it sheds more)"; return NULL; }
        if (p.delay_ms > 3600000) p.delay_ms = 3600000;
        CANDIDATE(power = p);
        s->power = p;
        settings_save();
        zap_config_changed();
        return zap_config_json();
    }

    if (!strcmp(cmd, "get_pins")) return zap_pins_json();
    /* set_pins {oled{enabled,sda,scl,addr}, buttons:[{n, used, pin, active_high,
     *           pull: none|up|down, action: toggle|on|off|timer|all_off|screen, target, minutes}]} */
    if (!strcmp(cmd, "set_pins")) {
        oled_cfg_t ol = s->oled;
        zap_btn_cfg_t bt[ZAP_MAX_BTN];
        memcpy(bt, s->btn, sizeof(bt));
        cJSON *v, *jo = cJSON_GetObjectItem(req, "oled");
        if (cJSON_IsObject(jo)) {
            if (cJSON_IsBool(v = cJSON_GetObjectItem(jo, "enabled"))) ol.enabled = cJSON_IsTrue(v);
            get_u32(jo, "sda", &ol.sda);
            get_u32(jo, "scl", &ol.scl);
            get_u32(jo, "addr", &ol.addr);
        }
        inverter_cfg_t inv = s->inverter;
        cJSON *ji = cJSON_GetObjectItem(req, "inverter");
        if (cJSON_IsObject(ji)) {
            get_u32(ji, "tx_pin", &inv.tx_pin);
            get_u32(ji, "rx_pin", &inv.rx_pin);
        }
        cJSON *jb = cJSON_GetObjectItem(req, "buttons"), *it;
        cJSON_ArrayForEach(it, jb) {
            uint32_t n, u;
            if (!get_u32(it, "n", &n) || n >= ZAP_MAX_BTN) { *err = "buttons: n 0..3"; return NULL; }
            zap_btn_cfg_t *b = &bt[n];
            if (cJSON_IsBool(v = cJSON_GetObjectItem(it, "used"))) b->used = cJSON_IsTrue(v);
            if (get_u32(it, "pin", &u)) b->pin = (uint8_t)u;
            if (cJSON_IsBool(v = cJSON_GetObjectItem(it, "active_high"))) b->active_high = cJSON_IsTrue(v);
            if (cJSON_IsString(v = cJSON_GetObjectItem(it, "pull")))
                b->pull = !strcmp(v->valuestring, "up") ? 1 : !strcmp(v->valuestring, "down") ? 2 : 0;
            if (cJSON_IsString(v = cJSON_GetObjectItem(it, "action"))) {
                int a = zap_btn_action_parse(v->valuestring);
                if (a < 0) { *err = "action: toggle / on / off / timer / all_off / screen"; return NULL; }
                b->action = (uint8_t)a;
            }
            if (get_u32(it, "target", &u)) {
                if (u >= ZAP_MAX_CH) { *err = "target: channel 0..7"; return NULL; }
                b->target = (uint8_t)u;
            }
            if (get_u32(it, "minutes", &u)) b->minutes = (uint16_t)(u > 10080 ? 10080 : u);
        }
        settings_t *cand = malloc(sizeof(settings_t));
        if (!cand) { *err = "no memory"; return NULL; }
        *cand = *s;
        cand->oled = ol;
        cand->inverter = inv;
        memcpy(cand->btn, bt, sizeof(bt));
        const char *e = zap_pins_check(cand);
        free(cand);
        if (e) { *err = e; return NULL; }
        s->oled = ol;
        bool inv_moved = inv.tx_pin != s->inverter.tx_pin || inv.rx_pin != s->inverter.rx_pin;
        s->inverter = inv;
        memcpy(s->btn, bt, sizeof(bt));
        settings_save();
        zap_config_changed();
        if (inv_moved) inverter_config_changed();
        vTaskDelay(pdMS_TO_TICKS(400));   /* let the display task re-init the OLED */
        return zap_pins_json();
    }
    if (!strcmp(cmd, "get_display")) return display_json();
    if (!strcmp(cmd, "set_display")) {
        display_cfg_t c = s->display;
        if (!parse_names(cJSON_GetObjectItem(req, "items"), s_disp_ids, DISP_COUNT, &c.items) ||
            !parse_names(cJSON_GetObjectItem(req, "wake"), s_wake_ids, 2, &c.wake)) {
            *err = "unknown item"; return NULL;
        }
        uint32_t v;
        if (get_u32(req, "timeout_s", &v)) c.timeout_s = v > 86400 ? 86400 : v;
        if (get_u32(req, "contrast", &v)) c.contrast = v > 255 ? 255 : v;
        if (get_u32(req, "log_lines", &v)) c.log_lines = v < 1 ? 1 : (v > 4 ? 4 : v);
        s->display = c;
        settings_save();
        display_config_changed();
        return display_json();
    }
    if (!strcmp(cmd, "display_wake")) {
        display_wake();
        return cJSON_CreateString("screen on");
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

    /* factory_reset {keep_wifi=true}: erase all settings of this program and reboot */
    if (!strcmp(cmd, "factory_reset")) {
        cJSON *kw = cJSON_GetObjectItem(req, "keep_wifi");
        bool keep = !cJSON_IsBool(kw) || cJSON_IsTrue(kw);
        xTaskCreate(factory_reset_task, "freset", 3072, (void *)(uintptr_t)keep, 5, NULL);
        return cJSON_CreateString(keep ? "settings erased, Wi-Fi kept, rebooting" : "settings and Wi-Fi erased, rebooting");
    }
    if (!strcmp(cmd, "reboot")) {
        xTaskCreate(reboot_task, "reboot", 2048, NULL, 5, NULL);
        return cJSON_CreateString("rebooting, outputs are held");
    }
    if (!strcmp(cmd, "bootloader")) {
        xTaskCreate(bootloader_task, "to_dl", 3072, NULL, 5, NULL);
        return cJSON_CreateString("rebooting into ROM download mode, outputs are held");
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
            if (strcmp(cmd->valuestring, "status") && strcmp(cmd->valuestring, "info") &&
                strcmp(cmd->valuestring, "ping") && strcmp(cmd->valuestring, "get_screen")) {
                ESP_LOGI(TAG, "[%s] %s -> %s", transport, cmd->valuestring, err ? err : "ok");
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
