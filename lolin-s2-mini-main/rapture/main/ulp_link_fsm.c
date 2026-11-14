/*
 * Classic ESP32: the main CPU's side of the ULP-FSM program (ulp_fsm/main.S):
 * the watchdog of the main CPU and the square wave. Same functions as ulp_link.c
 * (S2 / S3) for health.c and the ulp_square module; the pump guard is not here.
 *
 * The ULP survives a reboot of the main CPU (its own reset, a crash, an OTA
 * restart): the new firmware attaches to it instead of reloading it.
 */
#include <string.h>
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "ulp.h"
#include "ulp_link.h"
#include "ulp_main.h"

static const char *TAG = "ulp";

extern const uint8_t ulp_bin_start[] asm("_binary_ulp_main_bin_start");
extern const uint8_t ulp_bin_end[] asm("_binary_ulp_main_bin_end");

#define TICK_US   10000      /* the ULP runs every 10 ms */
#define MAGIC     0x5A17u
#define LO(v)     ((v) & 0xFFFFu)

static bool s_running, s_attached;
static int s_sq_gpio;        /* square wave pin (GPIO number), 0 = none */

static bool heartbeat_moves(void)
{
    uint32_t a = LO(ulp_heartbeat);
    esp_rom_delay_us(3 * TICK_US);
    return LO(ulp_heartbeat) != a;
}

bool ulp_link_init(void)
{
    if (s_running) return s_attached;
    if (LO(ulp_magic) == MAGIC && heartbeat_moves()) {
        s_attached = s_running = true;
        /* the square wave goes on through the reboot: find its pin again */
        uint32_t io = LO(ulp_sq_io);
        for (int g = 0; io && g < GPIO_NUM_MAX; g++) {
            if (rtc_gpio_is_valid_gpio((gpio_num_t)g) && rtc_io_number_get((gpio_num_t)g) == (int)io - 1) s_sq_gpio = g;
        }
        ESP_LOGI(TAG, "ULP-FSM already running: attached (%u watchdog resets so far)", (unsigned)LO(ulp_wdt_resets));
        return true;
    }
    esp_err_t e = ulp_load_binary(0, ulp_bin_start, (ulp_bin_end - ulp_bin_start) / sizeof(uint32_t));
    if (e == ESP_OK) {
        ulp_wdt_ticks = 0;
        ulp_sq_io = 0;
        ulp_sq_half = 50;
        ulp_wdt_resets = 0;
        ulp_wdt_fired = 0;
        ulp_set_wakeup_period(0, TICK_US);
        e = ulp_run(&ulp_entry - RTC_SLOW_MEM);
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "ULP-FSM start failed: %s", esp_err_to_name(e));
        return false;
    }
    s_running = true;
    ESP_LOGI(TAG, "ULP-FSM started (watchdog of the main CPU, square wave)");
    return false;
}

bool ulp_link_running(void) { return s_running; }
bool ulp_link_attached(void) { return s_attached; }

void ulp_link_feed_main(void)
{
    if (s_running) ulp_main_beat = LO(ulp_main_beat + 1);
}

void ulp_link_set_wdt(uint32_t ms)
{
    if (!s_running) return;
    uint32_t t = ms ? (ms + TICK_US / 1000 - 1) / (TICK_US / 1000) : 0;
    if (t > 0xFFFE) t = 0xFFFE;
    ulp_silent = 0;
    ulp_wdt_ticks = t;
}

uint32_t ulp_link_wdt_fired(void)
{
    if (!s_running || !LO(ulp_wdt_fired)) return 0;
    ulp_wdt_fired = 0;
    uint32_t n = LO(ulp_wdt_resets);
    return n ? n : 1;
}

uint32_t ulp_link_wdt_resets(void) { return s_running ? LO(ulp_wdt_resets) : 0; }

/* asked for before the ULP was up (the preset starts before health_start) */
static bool s_sq_req;
static uint32_t s_sq_req_pin, s_sq_req_half;

void ulp_link_set_square(uint32_t pin, uint32_t half_ms)
{
    s_sq_req = true;
    s_sq_req_pin = pin;
    s_sq_req_half = half_ms;
    if (!s_running) return;
    int io = pin ? rtc_io_number_get((gpio_num_t)pin) : -1;
    if (pin && (io < 0 || !rtc_gpio_is_valid_gpio((gpio_num_t)pin))) {
        ESP_LOGW(TAG, "GPIO%u is not an RTC pin: no square wave", (unsigned)pin);
        pin = 0;
    }
    if (s_sq_gpio && (uint32_t)s_sq_gpio != pin) {
        ulp_sq_io = 0;
        esp_rom_delay_us(2 * TICK_US);   /* the ULP stops touching it */
        rtc_gpio_set_level((gpio_num_t)s_sq_gpio, 0);
        rtc_gpio_deinit((gpio_num_t)s_sq_gpio);
        s_sq_gpio = 0;
    }
    uint32_t t = half_ms / (TICK_US / 1000);
    ulp_sq_half = t < 1 ? 1 : t > 60000 ? 60000 : t;
    if (!pin) return;
    if ((uint32_t)s_sq_gpio != pin) {
        rtc_gpio_init((gpio_num_t)pin);
        rtc_gpio_set_direction((gpio_num_t)pin, RTC_GPIO_MODE_OUTPUT_ONLY);
        rtc_gpio_set_level((gpio_num_t)pin, 0);
        s_sq_gpio = (int)pin;
    }
    ulp_sq_cnt = 0;
    ulp_sq_io = (uint32_t)io + 1;
}

uint32_t ulp_link_square_pin(void) { return s_running && LO(ulp_sq_io) ? (uint32_t)s_sq_gpio : 0; }

void ulp_link_apply_pending(void)
{
    if (s_running && s_sq_req) ulp_link_set_square(s_sq_req_pin, s_sq_req_half);
}
