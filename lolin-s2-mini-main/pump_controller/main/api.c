#include <string.h>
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
#include "ulp_link.h"
#include "ota.h"
#include "board.h"
#include "analog.h"
#include "clock.h"
#include "display.h"
#include <time.h>

static const char *TAG = "api";
static SemaphoreHandle_t s_lock;

/* ------------------------------------------------------------------ helpers */

static cJSON *status_json(void)
{
    pump_status_t st;
    ulp_link_status(&st);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "pump_on", st.pump_on);
    cJSON_AddStringToObject(o, "phase", ulp_phase_str(st.phase));
    cJSON_AddStringToObject(o, "mode", ulp_mode_str(st.active.mode));
    cJSON *in = cJSON_AddObjectToObject(o, "inputs");
    cJSON_AddBoolToObject(in, "pressure", st.inputs & IN_PRESSURE_OK);
    cJSON_AddBoolToObject(in, "force_btn", st.inputs & IN_FORCE_BTN);
    cJSON_AddBoolToObject(in, "state_on", st.inputs & IN_STATE_ON);
    int raw, mv;
    bool aok = analog_get(&raw, &mv);
    cJSON *an = cJSON_AddObjectToObject(o, "analog13");
    cJSON_AddNumberToObject(an, "pin", settings_get()->pins.adc);
    cJSON_AddBoolToObject(an, "ok", aok);
    cJSON_AddNumberToObject(an, "raw", raw);
    cJSON_AddNumberToObject(an, "mv", mv);
    cJSON_AddNumberToObject(an, "max_raw", ANALOG_MAX_RAW);
    cJSON_AddNumberToObject(o, "time", clock_valid() ? (double)time(NULL) : 0);
    cJSON_AddNumberToObject(o, "usb", serial_api_usb_state());
    cJSON_AddBoolToObject(o, "screen_on", display_is_on());
    cJSON_AddNumberToObject(o, "phase_ms", st.phase_ms);
    cJSON_AddNumberToObject(o, "no_pressure_ms", st.no_pressure_ms);
    /* time left until the shutdown condition fires (only while running without pressure) */
    cJSON_AddNumberToObject(o, "shutdown_in_ms",
                            (st.phase == PHASE_RUN && !(st.inputs & IN_PRESSURE_OK) && st.no_pressure_ms < st.active.check_ms)
                                ? st.active.check_ms - st.no_pressure_ms : 0);
    cJSON_AddNumberToObject(o, "pause_left_ms", st.pause_left_ms);
    cJSON_AddStringToObject(o, "start_reason", ulp_start_str(st.start_reason));
    cJSON_AddStringToObject(o, "stop_reason", ulp_stop_str(st.stop_reason));
    cJSON_AddNumberToObject(o, "starts", st.starts);
    cJSON_AddNumberToObject(o, "dry_count", st.dry_count);
    cJSON_AddNumberToObject(o, "low_level_ms", st.low_level_ms);
    cJSON_AddNumberToObject(o, "low_count", st.low_count);
    cJSON_AddBoolToObject(o, "adc_fresh", st.adc_fresh);
    cJSON_AddNumberToObject(o, "total_on_s", st.total_on_s);
    cJSON *u = cJSON_AddObjectToObject(o, "ulp");
    cJSON_AddBoolToObject(u, "alive", st.alive);
    cJSON_AddNumberToObject(u, "heartbeat", st.heartbeat);
    cJSON_AddNumberToObject(u, "uptime_ms", st.uptime_ms);
    cJSON_AddBoolToObject(u, "attached_after_reboot", ulp_link_attached());
    cJSON_AddNumberToObject(o, "main_uptime_ms", (double)(esp_timer_get_time() / 1000));
    return o;
}

static cJSON *config_json(void)
{
    const pump_config_t *c = &settings_get()->pump;
    pump_status_t st;
    ulp_link_status(&st);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "mode", ulp_mode_str(c->mode));
    cJSON_AddNumberToObject(o, "debounce_ms", c->debounce_ms);
    cJSON_AddNumberToObject(o, "check_ms", c->check_ms);
    cJSON_AddNumberToObject(o, "max_run_ms", c->max_run_ms);
    cJSON_AddNumberToObject(o, "pause_ms", c->pause_ms);
    cJSON_AddNumberToObject(o, "adc_min_mv", c->adc_min_mv);
    cJSON_AddNumberToObject(o, "adc_delay_ms", c->adc_delay_ms);
    /* what the ULP actually applied after range checks */
    cJSON *a = cJSON_AddObjectToObject(o, "active");
    cJSON_AddStringToObject(a, "mode", ulp_mode_str(st.active.mode));
    cJSON_AddNumberToObject(a, "debounce_ms", st.active.debounce_ms);
    cJSON_AddNumberToObject(a, "check_ms", st.active.check_ms);
    cJSON_AddNumberToObject(a, "max_run_ms", st.active.max_run_ms);
    cJSON_AddNumberToObject(a, "pause_ms", st.active.pause_ms);
    cJSON_AddNumberToObject(a, "adc_min_mv", st.active.adc_min_mv);
    cJSON_AddNumberToObject(a, "adc_delay_ms", st.active.adc_delay_ms);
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

static bool get_u32(cJSON *req, const char *key, uint32_t *out)
{
    cJSON *v = cJSON_GetObjectItem(req, key);
    if (!cJSON_IsNumber(v) || v->valuedouble < 0 || v->valuedouble > 4294967295.0) return false;
    *out = (uint32_t)v->valuedouble;
    return true;
}

static bool parse_mode(cJSON *req, uint32_t *mode)
{
    cJSON *v = cJSON_GetObjectItem(req, "mode");
    if (!cJSON_IsString(v)) return false;
    if (strcmp(v->valuestring, "auto") == 0) { *mode = MODE_AUTO; return true; }
    if (strcmp(v->valuestring, "off") == 0)  { *mode = MODE_OFF;  return true; }
    return false;
}

/* Busy-loop at top priority to simulate a hung main CPU (Wi-Fi, HTTP, display
 * all freeze). The ULP keeps controlling the pump. */
static void stall_task(void *arg)
{
    uint32_t ms = (uint32_t)(uintptr_t)arg;
    ESP_LOGW(TAG, "main CPU stall for %u ms: everything except the ULP freezes", (unsigned)ms);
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

/* ------------------------------------------------------------------ display */

static const char *const s_disp_ids[DISP_COUNT] = {
    "name", "pump", "bar", "conn", "ip", "time", "pin14", "pin10", "pin15", "pin8", "adc13", "logs",
};
static const char *const s_wake_ids[3] = {"pressure", "pump", "button"};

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
    cJSON_AddNumberToObject(o, "log_lines", c->log_lines);
    cJSON *wake = cJSON_AddArrayToObject(o, "wake");
    for (int i = 0; i < 3; i++) {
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

/* ------------------------------------------------------------------ pins */

static cJSON *pins_json(void)
{
    const settings_t *s = settings_get();
    const pump_pins_t *p = &s->pins;
    cJSON *used = cJSON_CreateArray();
    board_add_use(used, p->pressure, "pressure", "Давление гидрофора (вход)");
    board_add_use(used, p->button, "button", "Кнопка пуска (вход)");
    board_add_use(used, p->pump, "pump", "Насос (выход)");
    board_add_use(used, p->state, "state", "Состояние (вход)");
    board_add_use(used, p->adc, "adc", "Аналоговый уровень (АЦП)");
    if (s->oled.enabled) {
        board_add_use(used, s->oled.sda, "oled_sda", "Экран SDA");
        board_add_use(used, s->oled.scl, "oled_scl", "Экран SCL");
    }
    cJSON *o = board_pins_json(used);
    cJSON *roles = cJSON_AddObjectToObject(o, "roles");
    cJSON *r_ulp = cJSON_AddArrayToObject(roles, "ulp"), *r_adc = cJSON_AddArrayToObject(roles, "adc"),
          *r_i2c = cJSON_AddArrayToObject(roles, "i2c");
    for (int g = 1; g <= 46; g++) {
        if (board_pin_is_rtc(g)) cJSON_AddItemToArray(r_ulp, cJSON_CreateNumber(g));
        if (board_pin_adc(g)) cJSON_AddItemToArray(r_adc, cJSON_CreateNumber(g));
        if (board_pin_exists(g) && !board_reserved_reason(g)) cJSON_AddItemToArray(r_i2c, cJSON_CreateNumber(g));
    }
    cJSON *c = cJSON_AddObjectToObject(o, "config");
    cJSON_AddNumberToObject(c, "pressure", p->pressure);
    cJSON_AddNumberToObject(c, "button", p->button);
    cJSON_AddNumberToObject(c, "pump", p->pump);
    cJSON_AddNumberToObject(c, "state", p->state);
    cJSON_AddNumberToObject(c, "adc", p->adc);
    cJSON_AddBoolToObject(c, "pressure_active_high", p->flags & PF_PRESSURE_HIGH);
    cJSON_AddBoolToObject(c, "button_active_high", p->flags & PF_BUTTON_HIGH);
    cJSON_AddBoolToObject(c, "state_active_high", p->flags & PF_STATE_HIGH);
    cJSON_AddBoolToObject(c, "pump_active_low", p->flags & PF_PUMP_LOW);
    const char *in_names[3] = {"pressure", "button", "state"};
    cJSON *pu = cJSON_AddObjectToObject(c, "pullup");
    cJSON *pd = cJSON_AddObjectToObject(c, "pulldown");
    for (int i = 0; i < 3; i++) {
        cJSON_AddBoolToObject(pu, in_names[i], p->flags & (1u << (PF_PULLUP_SHIFT + i)));
        cJSON_AddBoolToObject(pd, in_names[i], p->flags & (1u << (PF_PULLDOWN_SHIFT + i)));
    }
    cJSON *ol = cJSON_AddObjectToObject(c, "oled");
    cJSON_AddBoolToObject(ol, "enabled", s->oled.enabled);
    cJSON_AddNumberToObject(ol, "sda", s->oled.sda);
    cJSON_AddNumberToObject(ol, "scl", s->oled.scl);
    cJSON_AddNumberToObject(ol, "addr", s->oled.addr);
    cJSON_AddBoolToObject(ol, "found", display_oled_found());
    pump_pins_t act;
    ulp_link_active_pins(&act);
    cJSON *a = cJSON_AddObjectToObject(c, "ulp_active");
    cJSON_AddNumberToObject(a, "pressure", act.pressure);
    cJSON_AddNumberToObject(a, "button", act.button);
    cJSON_AddNumberToObject(a, "pump", act.pump);
    cJSON_AddNumberToObject(a, "state", act.state);
    return o;
}

static void set_flag(uint32_t *f, uint32_t bit, cJSON *obj, const char *key)
{
    cJSON *v = cJSON_GetObjectItem(obj, key);
    if (!cJSON_IsBool(v)) return;
    if (cJSON_IsTrue(v)) *f |= bit; else *f &= ~bit;
}

/* set_pins {pressure, button, pump, state, adc, *_active_high, pump_active_low,
 *           pullup{pressure,button,state}, pulldown{...}, oled{enabled,sda,scl,addr}} */
static const char *set_pins(cJSON *req)
{
    settings_t *s = settings_get();
    pump_pins_t p = s->pins;
    oled_cfg_t ol = s->oled;
    uint32_t *fields[5] = {&p.pressure, &p.button, &p.pump, &p.state, &p.adc};
    const char *keys[5] = {"pressure", "button", "pump", "state", "adc"};
    for (int i = 0; i < 5; i++) get_u32(req, keys[i], fields[i]);
    set_flag(&p.flags, PF_PRESSURE_HIGH, req, "pressure_active_high");
    set_flag(&p.flags, PF_BUTTON_HIGH, req, "button_active_high");
    set_flag(&p.flags, PF_STATE_HIGH, req, "state_active_high");
    set_flag(&p.flags, PF_PUMP_LOW, req, "pump_active_low");
    const char *in_names[3] = {"pressure", "button", "state"};
    cJSON *pu = cJSON_GetObjectItem(req, "pullup"), *pd = cJSON_GetObjectItem(req, "pulldown");
    for (int i = 0; i < 3; i++) {
        if (cJSON_IsObject(pu)) set_flag(&p.flags, 1u << (PF_PULLUP_SHIFT + i), pu, in_names[i]);
        if (cJSON_IsObject(pd)) set_flag(&p.flags, 1u << (PF_PULLDOWN_SHIFT + i), pd, in_names[i]);
    }
    cJSON *jo = cJSON_GetObjectItem(req, "oled");
    if (cJSON_IsObject(jo)) {
        cJSON *v = cJSON_GetObjectItem(jo, "enabled");
        if (cJSON_IsBool(v)) ol.enabled = cJSON_IsTrue(v);
        get_u32(jo, "sda", &ol.sda);
        get_u32(jo, "scl", &ol.scl);
        get_u32(jo, "addr", &ol.addr);
    }
    /* checks: ULP pins must be RTC GPIOs, the analog pin an ADC pin, nothing used twice */
    for (int i = 0; i < 4; i++) {
        if (*fields[i] && !board_pin_is_rtc((int)*fields[i])) return "pressure / button / pump / state: RTC pins only (GPIO1-18, 21)";
    }
    if (p.adc && !board_pin_adc((int)p.adc)) return "analog input: ADC pins only (GPIO1-18)";
    if (ol.enabled) {
        if (!board_pin_exists((int)ol.sda) || !board_pin_exists((int)ol.scl) || board_reserved_reason((int)ol.sda) ||
            board_reserved_reason((int)ol.scl)) return "OLED: SDA/SCL must be free header pins";
        if (ol.addr != 0x3C && ol.addr != 0x3D) return "OLED address: 0x3C or 0x3D";
    }
    uint32_t all[7] = {p.pressure, p.button, p.pump, p.state, p.adc, ol.enabled ? ol.sda : 0, ol.enabled ? ol.scl : 0};
    for (int i = 0; i < 7; i++) {
        for (int j = i + 1; j < 7; j++) {
            if (all[i] && all[i] == all[j]) return "the same GPIO is used twice";
        }
    }
    if (!p.pump) return "the pump output must be wired";
    if (ulp_link_set_pins(&p) != ESP_OK) return "ulp_timeout";
    s->pins = p;
    s->oled = ol;
    settings_save();
    return NULL;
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
    if (!strcmp(cmd, "get_config")) return config_json();

    if (!strcmp(cmd, "set_config") || !strcmp(cmd, "set_mode")) {
        pump_config_t c = s->pump;
        uint32_t mode;
        if (parse_mode(req, &mode)) c.mode = mode;
        get_u32(req, "debounce_ms", &c.debounce_ms);
        get_u32(req, "check_ms", &c.check_ms);
        get_u32(req, "max_run_ms", &c.max_run_ms);
        get_u32(req, "pause_ms", &c.pause_ms);
        get_u32(req, "adc_min_mv", &c.adc_min_mv);
        get_u32(req, "adc_delay_ms", &c.adc_delay_ms);
        if (ulp_link_set_config(&c) != ESP_OK) { *err = "ulp_timeout"; return NULL; }
        /* keep what the ULP accepted after its range checks */
        pump_status_t st;
        ulp_link_status(&st);
        s->pump = st.active;
        settings_save();
        return config_json();
    }

    /* start: pump on now, runs until the shutdown condition (same as the GPIO10 button).
     * stop:  pump off now; restarts after the pause (or waits if pause = 0). */
    if (!strcmp(cmd, "start") || !strcmp(cmd, "stop")) {
        esp_err_t e = ulp_link_command(!strcmp(cmd, "start") ? CMD_START : CMD_STOP, 0);
        if (e == ESP_ERR_INVALID_STATE) { *err = "rejected: mode is off"; return NULL; }
        if (e != ESP_OK) { *err = "ulp_timeout"; return NULL; }
        return status_json();
    }

    if (!strcmp(cmd, "get_pins")) return pins_json();
    if (!strcmp(cmd, "set_pins")) {
        const char *e = set_pins(req);
        if (e) { *err = e; return NULL; }
        vTaskDelay(pdMS_TO_TICKS(300));   /* let the display task re-init the OLED */
        return pins_json();
    }
    if (!strcmp(cmd, "get_display")) return display_json();
    if (!strcmp(cmd, "set_display")) {
        display_cfg_t c = s->display;
        if (!parse_names(cJSON_GetObjectItem(req, "items"), s_disp_ids, DISP_COUNT, &c.items) ||
            !parse_names(cJSON_GetObjectItem(req, "wake"), s_wake_ids, 3, &c.wake)) {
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
        return cJSON_CreateString("rebooting main CPU, ULP keeps running");
    }
    if (!strcmp(cmd, "bootloader")) {
        xTaskCreate(bootloader_task, "to_dl", 3072, NULL, 5, NULL);
        return cJSON_CreateString("rebooting into ROM download mode, ULP keeps running");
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
