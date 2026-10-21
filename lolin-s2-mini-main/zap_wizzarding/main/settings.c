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
    snprintf(s->name, sizeof(s->name), "Zap %s", device_id() + 4);
    s->power.adc_pin       = 0;         /* no voltage measurement until set in the app */
    s->power.divider_x1000 = 11000;     /* 100k / 10k divider */
    s->power.low_mv        = 0;
    s->power.high_mv       = 0;
    s->power.hyst_mv       = 500;
    s->power.delay_ms      = 10000;
    s->power.volt_src      = 0;         /* ADC pin */
    s->inverter.mode        = INV_OFF;
    s->inverter.tx_pin      = 17;
    s->inverter.rx_pin      = 18;
    s->inverter.poll        = 1;
    s->inverter.interval_ms = 5000;
    s->inverter.check_crc   = 1;
    s->inverter.feed_grid   = 1;
    s->inverter.rated_va    = 5000;
    s->display.items     = DISP_NAME | DISP_POWER | DISP_IP | DISP_TIME | DISP_CHANNELS;
    s->display.timeout_s = 0;
    s->display.contrast  = 0xCF;
    s->display.log_lines = 2;
    s->display.wake      = WAKE_CHANNEL | WAKE_SHED;
    s->display.tz_offset_min = 0;
    oled_cfg_t ol = OLED_DEFAULT;
    s->oled = ol;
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
    /* zap keys ("z...") never collide with pump_controller's, in case a board is re-flashed */
    len = sizeof(s_settings.ch);
    nvs_get_blob(h, "zch", s_settings.ch, &len);
    zap_power_cfg_t pw;
    len = sizeof(pw);
    if (nvs_get_blob(h, "zpw2", &pw, &len) == ESP_OK && len == sizeof(pw)) s_settings.power = pw;
    inverter_cfg_t inv = s_settings.inverter;   /* defaults for fields an older blob lacks */
    len = sizeof(inv);
    if (nvs_get_blob(h, "zinv", &inv, &len) == ESP_OK && len <= sizeof(inv) && len >= 24) s_settings.inverter = inv;
    if (!s_settings.inverter.rated_va) s_settings.inverter.rated_va = 5000;
    inverter_sim_t sim;
    len = sizeof(sim);
    if (nvs_get_blob(h, "zsim", &sim, &len) == ESP_OK && len == sizeof(sim)) s_settings.inv_sim = sim;
    display_cfg_t dc;
    len = sizeof(dc);
    oled_cfg_t ol;
    len = sizeof(ol);
    if (nvs_get_blob(h, "zoled", &ol, &len) == ESP_OK && len == sizeof(ol)) s_settings.oled = ol;
    len = sizeof(s_settings.btn);
    if (nvs_get_blob(h, "zbtn", s_settings.btn, &len) != ESP_OK || len != sizeof(s_settings.btn))
        memset(s_settings.btn, 0, sizeof(s_settings.btn));
    len = sizeof(dc);
    if (nvs_get_blob(h, "zdisp", &dc, &len) == ESP_OK && len == sizeof(dc)) {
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
    nvs_set_blob(h, "zch", s_settings.ch, sizeof(s_settings.ch));
    nvs_set_blob(h, "zpw2", &s_settings.power, sizeof(s_settings.power));
    nvs_erase_key(h, "zpw");
    nvs_set_blob(h, "zinv", &s_settings.inverter, sizeof(s_settings.inverter));
    nvs_set_blob(h, "zsim", &s_settings.inv_sim, sizeof(s_settings.inv_sim));
    nvs_set_blob(h, "zdisp", &s_settings.display, sizeof(s_settings.display));
    nvs_set_blob(h, "zoled", &s_settings.oled, sizeof(s_settings.oled));
    nvs_set_blob(h, "zbtn", s_settings.btn, sizeof(s_settings.btn));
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
