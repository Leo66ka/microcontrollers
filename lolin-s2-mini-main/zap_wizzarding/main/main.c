/*
 * Zap Wizzarding (Lolin S2 Mini, ESP32-S2): power channels for solar / battery
 * systems, built on the Tears Of Rapture controller base (Wi-Fi, USB, OTA, OLED).
 *
 *  zap.c     : channels, timers, schedules, voltage load shedding
 *  the rest  : Wi-Fi + mDNS + HTTP API, USB API, OLED, settings in NVS
 */
#include "esp_log.h"
#include "api.h"
#include "clock.h"
#include "display.h"
#include "net.h"
#include "ota.h"
#include "serial_api.h"
#include "settings.h"
#include "zap.h"
#include "inverter.h"

static const char *TAG = "main";

void app_main(void)
{
    settings_init();
    clock_init();
    zap_init();          /* outputs restored right away (held through reboots) */
    zap_start();
    inverter_start();      /* solar inverter on the COM port (or the simulator) */

    serial_api_start();  /* USB: logs + JSON API */
    ESP_LOGI(TAG, "Zap Wizzarding fw %s, id %s", FW_VERSION, device_id());
    display_start();
    net_start();
    ota_mark_valid_when_healthy();
}
