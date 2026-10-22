/*
 * First start after an update from pump_controller or zap_wizzarding: their
 * settings (NVS, namespace "tor") become this board's preset, built from the
 * same blocks the app offers (pins, modules, signals). Which program we came
 * from is read from the other OTA slot.
 */
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "nvs.h"
#include "migrate.h"

static const char *TAG = "migrate";

/* ---- layouts of the old programs (copied from their headers) */
typedef struct { uint32_t enabled, sda, scl, addr; } old_oled_t;
typedef struct { uint32_t mode, debounce_ms, check_ms, max_run_ms, pause_ms, adc_min_mv, adc_delay_ms; } old_pump_t;
typedef struct { uint32_t pressure, button, pump, state, flags, adc; } old_pins_t;
typedef struct {
    char name[16];
    uint8_t used, pin, active_low, priority, sched_on, pad;
    uint16_t on_min, off_min;
} old_ch_t;
typedef struct { uint8_t used, pin, active_high, pull, action, target; uint16_t minutes; } old_btn_t;
typedef struct { uint32_t adc_pin, divider_x1000, low_mv, high_mv, hyst_mv, delay_ms, volt_src; } old_power_t;
typedef struct { uint32_t mode, tx_pin, rx_pin, poll, interval_ms, check_crc, feed_grid, rated_va; } old_inv_t;

#define PF_PRESSURE_HIGH (1u << 0)
#define PF_BUTTON_HIGH   (1u << 1)
#define PF_STATE_HIGH    (1u << 2)
#define PF_PUMP_LOW      (1u << 3)

static bool get(nvs_handle_t h, const char *k, void *buf, size_t size, size_t min)
{
    size_t len = size;
    return nvs_get_blob(h, k, buf, &len) == ESP_OK && len >= min && len <= size;
}

static const char *previous_program(void)
{
    static esp_app_desc_t prev;
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (!other || esp_ota_get_partition_description(other, &prev) != ESP_OK) return "";
    return prev.project_name;
}

static cJSON *pin(cJSON *pins, const char *type, int gpio, const char *label)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", type);
    cJSON_AddNumberToObject(p, "gpio", gpio);
    cJSON_AddStringToObject(p, "label", label);
    cJSON_AddItemToArray(pins, p);
    return p;
}

static void add_oled(cJSON *pins, const old_oled_t *o)
{
    if (!o->enabled) return;
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", "i2c");
    cJSON *g = cJSON_AddArrayToObject(p, "gpio");
    cJSON_AddItemToArray(g, cJSON_CreateNumber(o->sda));
    cJSON_AddItemToArray(g, cJSON_CreateNumber(o->scl));
    cJSON_AddStringToObject(p, "label", "Экран");
    cJSON_AddStringToObject(p, "device", "ssd1306");
    cJSON_AddNumberToObject(p, "addr", o->addr);
    cJSON_AddItemToArray(pins, p);
}

static cJSON *signal(cJSON *sigs, const char *id, const char *name, const char *icon)
{
    cJSON *s = cJSON_CreateObject();
    cJSON_AddStringToObject(s, "id", id);
    cJSON_AddStringToObject(s, "name", name);
    if (icon) cJSON_AddStringToObject(s, "icon", icon);
    cJSON_AddItemToArray(sigs, s);
    return s;
}

static void src_module(cJSON *s, const char *mod, const char *out)
{
    cJSON *src = cJSON_AddObjectToObject(s, "src");
    cJSON_AddStringToObject(src, "type", "module");
    cJSON_AddStringToObject(src, "module", mod);
    cJSON_AddStringToObject(src, "out", out);
}

static void src_pin(cJSON *s, int gpio)
{
    cJSON *src = cJSON_AddObjectToObject(s, "src");
    cJSON_AddStringToObject(src, "type", "pin");
    cJSON_AddNumberToObject(src, "pin", gpio);
}

/* ------------------------------------------------------------------ pump_controller */

static cJSON *from_pump(nvs_handle_t h)
{
    old_pump_t c = {.mode = 1, .debounce_ms = 300, .check_ms = 60000, .pause_ms = 1800000, .adc_delay_ms = 5000};
    old_pins_t p = {14, 10, 15, 8, 7u << 8, 13};
    old_oled_t o = {1, 11, 12, 0x3C};
    get(h, "pump4", &c, sizeof(c), sizeof(c));
    get(h, "ppins", &p, sizeof(p), sizeof(p));
    get(h, "oled", &o, sizeof(o), sizeof(o));

    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "name", "Насос (перенесено)");
    cJSON *pins = cJSON_AddArrayToObject(j, "pins");
    cJSON *mods = cJSON_AddArrayToObject(j, "modules");
    cJSON *sigs = cJSON_AddArrayToObject(j, "signals");
    add_oled(pins, &o);
    if (p.adc) {
        cJSON *a = pin(pins, "adc", (int)p.adc, "Уровень");
        cJSON_AddStringToObject(a, "unit", "В");
        cJSON_AddNumberToObject(a, "decimals", 2);
    }
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "id", "pump");
    cJSON_AddStringToObject(m, "type", "pump_guard");
    cJSON_AddStringToObject(m, "name", "Насос");
    cJSON_AddStringToObject(m, "icon", "water_drop");
    cJSON_AddNumberToObject(m, "pressure", p.pressure);
    cJSON_AddNumberToObject(m, "button", p.button);
    cJSON_AddNumberToObject(m, "pump", p.pump);
    cJSON_AddNumberToObject(m, "state", p.state);
    cJSON_AddBoolToObject(m, "pressure_active_high", p.flags & PF_PRESSURE_HIGH);
    cJSON_AddBoolToObject(m, "button_active_high", p.flags & PF_BUTTON_HIGH);
    cJSON_AddBoolToObject(m, "state_active_high", p.flags & PF_STATE_HIGH);
    cJSON_AddBoolToObject(m, "pump_active_low", p.flags & PF_PUMP_LOW);
    cJSON *pull = cJSON_AddObjectToObject(m, "pull");
    static const char *const in[3] = {"pressure", "button", "state"};
    for (int k = 0; k < 3; k++) {
        bool up = p.flags & (1u << (8 + k)), down = p.flags & (1u << (11 + k));
        cJSON_AddStringToObject(pull, in[k], up ? "up" : down ? "down" : "none");
    }
    cJSON_AddStringToObject(m, "mode", c.mode ? "auto" : "off");
    cJSON_AddNumberToObject(m, "check_s", c.check_ms / 1000.0);
    cJSON_AddNumberToObject(m, "pause_s", c.pause_ms / 1000.0);
    cJSON_AddNumberToObject(m, "max_run_s", c.max_run_ms / 1000.0);
    cJSON_AddNumberToObject(m, "debounce_ms", c.debounce_ms);
    if (p.adc && c.adc_min_mv) {
        cJSON *lv = cJSON_AddObjectToObject(m, "level");
        cJSON_AddStringToObject(lv, "signal", "level");
        cJSON_AddNumberToObject(lv, "min", c.adc_min_mv / 1000.0);
        cJSON_AddNumberToObject(lv, "delay_s", c.adc_delay_ms / 1000.0);
    }
    cJSON_AddItemToArray(mods, m);

    src_module(signal(sigs, "pump_on", "Насос", "water_drop"), "pump", "on");
    src_module(signal(sigs, "pressure", "Давление", "compress"), "pump", "pressure");
    cJSON *sd = signal(sigs, "shutdown", "До отключения", "timer");
    cJSON_AddStringToObject(sd, "unit", "с");
    cJSON_AddNumberToObject(sd, "decimals", 0);
    src_module(sd, "pump", "shutdown_in_s");
    if (p.adc) {
        cJSON *lv = signal(sigs, "level", "Уровень", "opacity");
        cJSON_AddStringToObject(lv, "kind", "value");
        cJSON_AddStringToObject(lv, "unit", "В");
        src_pin(lv, (int)p.adc);
    }
    return j;
}

/* ------------------------------------------------------------------ zap_wizzarding */

static cJSON *from_zap(nvs_handle_t h, uint8_t manual_out[8])
{
    old_ch_t ch[8] = {0};
    old_btn_t bt[4] = {0};
    old_power_t pw = {0};
    old_inv_t inv = {0};
    old_oled_t o = {1, 11, 12, 0x3C};
    get(h, "zch", ch, sizeof(ch), sizeof(ch));
    get(h, "zbtn", bt, sizeof(bt), sizeof(bt));
    get(h, "zpw2", &pw, sizeof(pw), sizeof(pw));
    get(h, "zinv", &inv, sizeof(inv), 24);
    get(h, "zoled", &o, sizeof(o), sizeof(o));
    size_t len = 8;
    if (nvs_get_blob(h, "zapst", manual_out, &len) != ESP_OK) memset(manual_out, 0, 8);

    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "name", "Zap (перенесено)");
    cJSON *pins = cJSON_AddArrayToObject(j, "pins");
    cJSON *mods = cJSON_AddArrayToObject(j, "modules");
    cJSON *sigs = cJSON_AddArrayToObject(j, "signals");
    add_oled(pins, &o);

    bool have_bat = false;
    if (pw.volt_src == 0 && pw.adc_pin) {
        cJSON *a = pin(pins, "adc", (int)pw.adc_pin, "Напряжение");
        cJSON_AddNumberToObject(a, "mul", pw.divider_x1000 / 1000.0);
        cJSON_AddStringToObject(a, "unit", "В");
        cJSON *b = signal(sigs, "bat", "Напряжение", "battery_full");
        cJSON_AddStringToObject(b, "kind", "value");
        cJSON_AddStringToObject(b, "unit", "В");
        src_pin(b, (int)pw.adc_pin);
        have_bat = true;
    }
    if (inv.mode) {
        if (inv.mode == 1) {
            cJSON *u = cJSON_CreateObject();
            cJSON_AddStringToObject(u, "type", "uart");
            cJSON *g = cJSON_AddArrayToObject(u, "gpio");
            cJSON_AddItemToArray(g, cJSON_CreateNumber(inv.tx_pin));
            cJSON_AddItemToArray(g, cJSON_CreateNumber(inv.rx_pin));
            cJSON_AddStringToObject(u, "label", "COM инвертора");
            cJSON_AddItemToArray(pins, u);
        }
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "id", "inv");
        cJSON_AddStringToObject(m, "type", "inverter");
        cJSON_AddStringToObject(m, "name", "Инвертор");
        cJSON_AddStringToObject(m, "icon", "solar_power");
        cJSON_AddStringToObject(m, "mode", inv.mode == 1 ? "uart" : "sim");
        if (inv.mode == 1) cJSON_AddNumberToObject(m, "uart", inv.tx_pin);
        cJSON_AddBoolToObject(m, "poll", inv.poll);
        cJSON_AddNumberToObject(m, "interval_ms", inv.interval_ms);
        cJSON_AddBoolToObject(m, "check_crc", inv.check_crc);
        cJSON_AddBoolToObject(m, "feed_grid", inv.rated_va ? inv.feed_grid : true);
        cJSON_AddNumberToObject(m, "rated_va", inv.rated_va ? inv.rated_va : 5000);
        cJSON_AddItemToArray(mods, m);
        src_module(signal(sigs, "pv", "Солнце", "wb_sunny"), "inv", "pv_w");
        cJSON_AddStringToObject(cJSON_GetArrayItem(sigs, cJSON_GetArraySize(sigs) - 1), "unit", "Вт");
        if (pw.volt_src == 1) {
            cJSON *b = signal(sigs, "bat", "Батарея", "battery_full");
            cJSON_AddStringToObject(b, "unit", "В");
            src_module(b, "inv", "bat_v");
            have_bat = true;
        }
    }
    bool shed = have_bat && (pw.low_mv || pw.high_mv);
    if (shed) {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "id", "shed");
        cJSON_AddStringToObject(m, "type", "shedding");
        cJSON_AddStringToObject(m, "name", "Разгрузка");
        cJSON_AddStringToObject(m, "source", "bat");
        cJSON_AddNumberToObject(m, "low", pw.low_mv / 1000.0);
        cJSON_AddNumberToObject(m, "high", pw.high_mv / 1000.0);
        cJSON_AddNumberToObject(m, "hyst", pw.hyst_mv / 1000.0);
        cJSON_AddNumberToObject(m, "delay_ms", pw.delay_ms);
        cJSON_AddItemToArray(mods, m);
    }
    static const char *const prio[3] = {"low", "high", "absolute"};
    for (int i = 0; i < 8; i++) {
        if (!ch[i].used) continue;
        char id[16], sid[16], name[17];
        snprintf(id, sizeof(id), "ch%d", i + 1);
        snprintf(sid, sizeof(sid), "ch%d_on", i + 1);
        memcpy(name, ch[i].name, 16);
        name[16] = 0;
        cJSON *p = pin(pins, "out", ch[i].pin, name);
        cJSON_AddBoolToObject(p, "active_low", ch[i].active_low);
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "id", id);
        cJSON_AddStringToObject(m, "type", "channel");
        cJSON_AddStringToObject(m, "name", name);
        cJSON_AddStringToObject(m, "priority", prio[ch[i].priority < 3 ? ch[i].priority : 0]);
        if (shed) cJSON_AddStringToObject(m, "shed", "shed");
        if (ch[i].sched_on) {
            cJSON *sc = cJSON_AddObjectToObject(m, "schedule");
            char t[8];
            cJSON_AddBoolToObject(sc, "enabled", true);
            snprintf(t, sizeof(t), "%02u:%02u", (unsigned)(ch[i].on_min / 60), (unsigned)(ch[i].on_min % 60));
            cJSON_AddStringToObject(sc, "on", t);
            snprintf(t, sizeof(t), "%02u:%02u", (unsigned)(ch[i].off_min / 60), (unsigned)(ch[i].off_min % 60));
            cJSON_AddStringToObject(sc, "off", t);
        }
        cJSON_AddItemToArray(mods, m);
        cJSON *s = signal(sigs, sid, name, "power");
        src_module(s, id, "on");
        cJSON *bind = cJSON_AddArrayToObject(s, "bind");
        cJSON *b = cJSON_CreateObject();
        cJSON_AddNumberToObject(b, "pin", ch[i].pin);
        cJSON_AddItemToArray(bind, b);
    }
    static const char *const act[5] = {"toggle", "on", "off", "timer", "all_off"};
    for (int i = 0; i < 4; i++) {
        if (!bt[i].used) continue;
        char sid[16], mid[16], label[24];
        snprintf(sid, sizeof(sid), "btn%d", i + 1);
        snprintf(mid, sizeof(mid), "b%d", i + 1);
        snprintf(label, sizeof(label), "Кнопка %d", i + 1);
        cJSON *p = pin(pins, "in", bt[i].pin, label);
        cJSON_AddStringToObject(p, "pull", bt[i].pull == 1 ? "up" : bt[i].pull == 2 ? "down" : "none");
        cJSON_AddBoolToObject(p, "active_low", !bt[i].active_high);
        src_pin(signal(sigs, sid, label, "touch_app"), bt[i].pin);
        if (bt[i].action >= 5) continue;   /* "wake the screen": nothing to do here */
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "id", mid);
        cJSON_AddStringToObject(m, "type", "button");
        cJSON_AddStringToObject(m, "name", label);
        cJSON_AddStringToObject(m, "input", sid);
        cJSON_AddStringToObject(m, "action", act[bt[i].action]);
        char t[16];
        snprintf(t, sizeof(t), "ch%d", bt[i].target + 1);
        cJSON_AddStringToObject(m, "target", t);
        cJSON_AddNumberToObject(m, "minutes", bt[i].minutes ? bt[i].minutes : 30);
        cJSON_AddItemToArray(mods, m);
    }
    return j;
}

cJSON *migrate_from(const char *prev, uint8_t manual_out[8], bool *is_zap)
{
    *is_zap = false;
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READONLY, &h) != ESP_OK) return NULL;
    cJSON *j = NULL;
    if (!strcmp(prev, "zap_wizzarding")) {
        j = from_zap(h, manual_out);
        *is_zap = true;
    } else if (!strcmp(prev, "pump_controller")) {
        j = from_pump(h);
    }
    nvs_close(h);
    if (j) ESP_LOGW(TAG, "settings of %s turned into a preset", prev);
    return j;
}

/* channel modules "ch1".."ch8" start with the manual states zap had (mod.c reads "rchan") */
void migrate_seed_channels(const uint8_t manual[8])
{
    struct { char id[16]; uint8_t manual, override, sched_prev, pad; } sv[8];
    memset(sv, 0, sizeof(sv));
    for (int i = 0; i < 8; i++) {
        snprintf(sv[i].id, sizeof(sv[i].id), "ch%d", i + 1);
        sv[i].manual = manual[i] ? 1 : 0;
    }
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "rchan", sv, sizeof(sv));
    nvs_commit(h);
    nvs_close(h);
}

cJSON *migrate_old_settings(uint8_t manual_out[8], bool *is_zap)
{
    return migrate_from(previous_program(), manual_out, is_zap);
}
