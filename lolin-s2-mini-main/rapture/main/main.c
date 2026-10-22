/*
 * Tears Of Rapture modular firmware (Lolin S2 Mini / S3 Mini).
 * One program for every board: what a board does comes from its preset
 * (cfg.c): pins, signals and their bindings, LED effects (fx.c), modules.
 */
#include "esp_log.h"
#include "api.h"
#include "cfg.h"
#include "clock.h"
#include "cloud.h"
#include "display.h"
#include "net.h"
#include "ota.h"
#include "serial_api.h"
#include "settings.h"
#include "tg.h"

static const char *TAG = "main";

void app_main(void)
{
    settings_init();
    clock_init();
    cfg_init();          /* pins, signals, LEDs from the stored preset */
    serial_api_start();  /* USB: logs + JSON API */
    ESP_LOGI(TAG, "Rapture fw %s, id %s", FW_VERSION, device_id());
    display_start();
    net_start();
    tg_start();          /* Telegram bot, if a token is set */
    cloud_start();       /* remote access through the MQTT broker, if set */
    ota_mark_valid_when_healthy();
}
