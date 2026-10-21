#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "settings.h"

static const char *TAG = "settings";
static settings_t s_settings;
static char s_id[16];

static void defaults(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "Pump %s", device_id() + 4);
    s->pump.mode        = MODE_AUTO;
    s->pump.debounce_ms = 300;
    s->pump.check_ms    = 60000;     /* shutdown condition: pressure within 1 min */
    s->pump.max_run_ms  = 0;         /* no limit */
    s->pump.pause_ms    = 1800000;   /* 30 min, then restart */
    s->pump.adc_min_mv  = 0;         /* low-level condition off */
    s->pump.adc_delay_ms = 5000;
    s->pins = (pump_pins_t){.pressure = 14, .button = 10, .pump = 15, .state = 8, .flags = PF_DEFAULT, .adc = 13};
    s->oled = (oled_cfg_t)OLED_DEFAULT;
    s->display.items     = DISP_NAME | DISP_PUMP | DISP_BAR | DISP_CONN | DISP_IP | DISP_TIME;
    s->display.timeout_s = 0;
    s->display.contrast  = 0xCF;
    s->display.log_lines = 2;
    s->display.wake      = WAKE_PRESSURE | WAKE_PUMP | WAKE_BUTTON;
    s->display.tz_offset_min = 0;
}

const char *device_id(void)
{
    if (!s_id[0]) {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(s_id, sizeof(s_id), "tor-%02x%02x%02x", mac[3], mac[4], mac[5]);
    }
    return s_id;
}

void settings_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    defaults(&s_settings);

    nvs_handle_t h;
    if (nvs_open("tor", NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "no saved settings, using defaults");
        return;
    }
    size_t len;
    len = sizeof(s_settings.name); nvs_get_str(h, "name", s_settings.name, &len);
    struct { uint32_t count; wifi_net_t nets[WIFI_MAX_NETS]; } blob;
    len = sizeof(blob);
    if (nvs_get_blob(h, "nets", &blob, &len) == ESP_OK && len == sizeof(blob) && blob.count <= WIFI_MAX_NETS) {
        s_settings.net_count = blob.count;
        memcpy(s_settings.nets, blob.nets, sizeof(blob.nets));
    } else {
        /* firmware 0.1.0 stored a single network */
        wifi_net_t old = {0};
        size_t l1 = sizeof(old.ssid), l2 = sizeof(old.pass);
        if (nvs_get_str(h, "ssid", old.ssid, &l1) == ESP_OK && old.ssid[0]) {
            nvs_get_str(h, "pass", old.pass, &l2);
            s_settings.nets[0] = old;
            s_settings.net_count = 1;
        }
    }
    pump_config_t p;
    len = sizeof(p);
    /* "pump4": layout of fw 0.8 (+ low analog level); older blobs are ignored */
    if (nvs_get_blob(h, "pump4", &p, &len) == ESP_OK && len == sizeof(p)) {
        s_settings.pump = p;
    }
    pump_pins_t pp;
    len = sizeof(pp);
    if (nvs_get_blob(h, "ppins", &pp, &len) == ESP_OK && len == sizeof(pp)) s_settings.pins = pp;
    oled_cfg_t oc;
    len = sizeof(oc);
    if (nvs_get_blob(h, "oled", &oc, &len) == ESP_OK && len == sizeof(oc)) s_settings.oled = oc;
    display_cfg_t dc;
    len = sizeof(dc);
    if (nvs_get_blob(h, "disp", &dc, &len) == ESP_OK && len == sizeof(dc)) {
        s_settings.display = dc;
    }
    nvs_close(h);
    ESP_LOGI(TAG, "loaded: name='%s', %u saved Wi-Fi network(s)", s_settings.name, (unsigned)s_settings.net_count);
}

settings_t *settings_get(void)
{
    return &s_settings;
}

void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed");
        return;
    }
    nvs_set_str(h, "name", s_settings.name);
    struct { uint32_t count; wifi_net_t nets[WIFI_MAX_NETS]; } blob;
    blob.count = s_settings.net_count;
    memcpy(blob.nets, s_settings.nets, sizeof(blob.nets));
    nvs_set_blob(h, "nets", &blob, sizeof(blob));
    nvs_erase_key(h, "ssid");   /* old single-network keys */
    nvs_erase_key(h, "pass");
    nvs_set_blob(h, "pump4", &s_settings.pump, sizeof(s_settings.pump));
    nvs_erase_key(h, "pump3");
    nvs_set_blob(h, "disp", &s_settings.display, sizeof(s_settings.display));
    nvs_set_blob(h, "ppins", &s_settings.pins, sizeof(s_settings.pins));
    nvs_set_blob(h, "oled", &s_settings.oled, sizeof(s_settings.oled));
    nvs_erase_key(h, "pump");
    nvs_erase_key(h, "pump2");
    nvs_commit(h);
    nvs_close(h);
}

int settings_wifi_find(const char *ssid)
{
    for (uint32_t i = 0; i < s_settings.net_count; i++) {
        if (strcmp(s_settings.nets[i].ssid, ssid) == 0) return (int)i;
    }
    return -1;
}

bool settings_wifi_add(const char *ssid, const char *pass)
{
    int i = settings_wifi_find(ssid);
    if (i < 0) {
        if (s_settings.net_count >= WIFI_MAX_NETS) return false;
        i = (int)s_settings.net_count++;
    }
    memset(&s_settings.nets[i], 0, sizeof(s_settings.nets[i]));
    strncpy(s_settings.nets[i].ssid, ssid, sizeof(s_settings.nets[i].ssid) - 1);
    strncpy(s_settings.nets[i].pass, pass, sizeof(s_settings.nets[i].pass) - 1);
    return true;
}

bool settings_wifi_remove(const char *ssid)
{
    int i = settings_wifi_find(ssid);
    if (i < 0) return false;
    for (uint32_t j = (uint32_t)i; j + 1 < s_settings.net_count; j++) {
        s_settings.nets[j] = s_settings.nets[j + 1];
    }
    s_settings.net_count--;
    memset(&s_settings.nets[s_settings.net_count], 0, sizeof(wifi_net_t));
    return true;
}

void settings_factory_reset(bool keep_wifi)
{
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_all(h);
    if (keep_wifi) {
        struct { uint32_t count; wifi_net_t nets[WIFI_MAX_NETS]; } blob;
        blob.count = s_settings.net_count;
        memcpy(blob.nets, s_settings.nets, sizeof(blob.nets));
        nvs_set_blob(h, "nets", &blob, sizeof(blob));
    }
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGW(TAG, "factory reset%s", keep_wifi ? " (Wi-Fi networks kept)" : "");
}
