/*
 * Tears Of Rapture pump controller (Lolin S2 Mini, ESP32-S2).
 *
 *  ULP-RISC-V : pump logic (ulp/main.c), independent of everything below
 *  main CPU   : Wi-Fi + mDNS + HTTP API, USB API, OLED, settings in NVS
 */
#include <stdio.h>
#include <inttypes.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "api.h"
#include "net.h"
#include "serial_api.h"
#include "settings.h"
#include "display.h"
#include "clock.h"
#include "ulp_link.h"
#include "ota.h"

static const char *TAG = "main";

void app_main(void)
{
    settings_init();
    ulp_link_start(&settings_get()->pump);   /* pump control is live from here on */

    serial_api_start();                      /* USB: logs + JSON API */
    ESP_LOGI(TAG, "Tears Of Rapture pump controller fw %s, id %s", FW_VERSION, device_id());
    clock_init();
    display_start();
    net_start();
    ota_mark_valid_when_healthy();          /* after an OTA update: confirm or roll back */
}
