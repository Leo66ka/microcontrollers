/*
 * Tears Of Rapture modular firmware (Lolin S2 Mini / S3 Mini).
 * One program for every board: what a board does comes from its preset
 * (cfg.c): pins, signals and their bindings, LED effects (fx.c), modules.
 */
#include <stdlib.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "soc/soc_caps.h"
#include "esp_log.h"
#include "api.h"
#include "ble.h"
#include "cfg.h"
#include "clock.h"
#include "cloud.h"
#include "link.h"
#include "display.h"
#include "net.h"
#include "ota.h"
#include "serial_api.h"
#include "settings.h"
#include "tg.h"
#include "health.h"

static const char *TAG = "main";

/* JSON trees are many small blocks: keep them in PSRAM, internal RAM is for Wi-Fi */
static void *json_malloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

void app_main(void)
{
#if SOC_SPIRAM_SUPPORTED
    cJSON_Hooks hooks = {.malloc_fn = json_malloc, .free_fn = free};
    cJSON_InitHooks(&hooks);
#else
    (void)json_malloc;   /* no PSRAM: default hooks, printing grows buffers with realloc */
#endif
    settings_init();
    clock_init();
    cfg_init();          /* pins, signals, LEDs from the stored preset */
    serial_api_start();  /* USB: logs + JSON API */
    health_start();      /* hang protection: supervisor, task watchdog, ULP watchdog */
    ESP_LOGI(TAG, "Rapture fw %s, id %s", FW_VERSION, device_id());
    display_start();
    net_start();
    ble_start();         /* Bluetooth LE link to the app (S3, C3, C6; nothing on the S2) */
    /* Telegram bot: hidden for now (code kept in tg.c, API get/set_telegram still answers)
    tg_start(); */
    cloud_start();       /* remote access through the MQTT broker, if set */
    link_init();         /* signals of other boards (LAN or broker) */
    ota_mark_valid_when_healthy();
}
