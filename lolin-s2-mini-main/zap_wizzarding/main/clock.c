/*
 * Wall clock: SNTP when the controller has internet, otherwise the time the
 * app sends on connect (set_time). The app also sends its UTC offset.
 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "clock.h"
#include "settings.h"

static const char *TAG = "clock";
static bool s_sntp_started;

static void apply_tz(int32_t offset_min)
{
    /* POSIX TZ has the opposite sign: UTC+2 is "UTC-2" */
    char tz[24];
    int32_t a = offset_min < 0 ? -offset_min : offset_min;
    snprintf(tz, sizeof(tz), "UTC%c%02ld:%02ld", offset_min >= 0 ? '-' : '+', (long)(a / 60), (long)(a % 60));
    setenv("TZ", tz, 1);
    tzset();
}

void clock_init(void)
{
    apply_tz(settings_get()->display.tz_offset_min);
}

void clock_on_network_up(void)
{
    if (s_sntp_started) return;
    s_sntp_started = true;
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    if (esp_netif_sntp_init(&cfg) == ESP_OK) {
        ESP_LOGI(TAG, "SNTP started");
    }
}

void clock_set(int64_t epoch_ms, int32_t tz_offset_min)
{
    struct timeval tv = {.tv_sec = epoch_ms / 1000, .tv_usec = (epoch_ms % 1000) * 1000};
    settimeofday(&tv, NULL);
    settings_t *s = settings_get();
    if (s->display.tz_offset_min != tz_offset_min) {
        s->display.tz_offset_min = tz_offset_min;
        settings_save();
    }
    apply_tz(tz_offset_min);
}

bool clock_valid(void)
{
    return time(NULL) > 1704067200;   /* after 2024-01-01: the clock has been set */
}
