#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "settings.h"
#include "store.h"

static const char *TAG = "settings";
static settings_t s_settings;
static char s_id[16];
static uint32_t s_rev;

uint32_t settings_rev(void) { return s_rev; }
void settings_touch(void) { s_rev++; }

typedef struct { uint32_t count; wifi_net_t nets[WIFI_MAX_NETS]; } nets_blob_t;

static void defaults(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "Rapture %s", device_id() + 4);
    s->display.items = DISP_NAME | DISP_CONN | DISP_IP | DISP_TIME | DISP_SIGNALS;
    s->display.contrast = 0xCF;
    s->display.wake_on_change = 1;
    s->display.page_s = 4;
    s->display.dim_level = 8;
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
    size_t len = sizeof(s_settings.name);
    nvs_get_str(h, "name", s_settings.name, &len);
    nets_blob_t blob;
    len = sizeof(blob);
    if (nvs_get_blob(h, "nets", &blob, &len) == ESP_OK && len == sizeof(blob) && blob.count <= WIFI_MAX_NETS) {
        s_settings.net_count = blob.count;
        memcpy(s_settings.nets, blob.nets, sizeof(blob.nets));
    }
    /* older firmware saved a shorter struct: new fields keep their defaults */
    display_cfg_t dc = s_settings.display;
    len = sizeof(dc);
    if (nvs_get_blob(h, "rdisp", &dc, &len) == ESP_OK && len >= 20 && len <= sizeof(dc)) s_settings.display = dc;
    nvs_close(h);
    ESP_LOGI(TAG, "loaded: name='%s', %u saved Wi-Fi network(s)", s_settings.name, (unsigned)s_settings.net_count);
}

settings_t *settings_get(void)
{
    return &s_settings;
}

void settings_save(void)
{
    s_rev++;
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed");
        return;
    }
    nvs_set_str(h, "name", s_settings.name);
    nets_blob_t blob = {.count = s_settings.net_count};
    memcpy(blob.nets, s_settings.nets, sizeof(blob.nets));
    nvs_set_blob(h, "nets", &blob, sizeof(blob));
    nvs_set_blob(h, "rdisp", &s_settings.display, sizeof(s_settings.display));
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
    for (uint32_t j = (uint32_t)i; j + 1 < s_settings.net_count; j++) s_settings.nets[j] = s_settings.nets[j + 1];
    s_settings.net_count--;
    memset(&s_settings.nets[s_settings.net_count], 0, sizeof(wifi_net_t));
    return true;
}

void settings_factory_reset(bool keep_wifi)
{
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        if (keep_wifi) {
            nets_blob_t blob = {.count = s_settings.net_count};
            memcpy(blob.nets, s_settings.nets, sizeof(blob.nets));
            nvs_set_blob(h, "nets", &blob, sizeof(blob));
        }
        nvs_commit(h);
        nvs_close(h);
    }
    store_erase();
    ESP_LOGW(TAG, "factory reset%s", keep_wifi ? " (Wi-Fi networks kept)" : "");
}
