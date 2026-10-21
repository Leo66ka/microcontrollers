/*
 * Main CPU (ESP32-S2, Lolin S2 Mini):
 *  - loads and starts the ULP-RISC-V program (blinks LED on GPIO15)
 *  - exchanges 32-bit words with the ULP through RTC slow memory
 *  - shows everything on the SSD1306 OLED (SDA=GPIO11, SCL=GPIO12)
 */
#include <stdio.h>
#include <inttypes.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/rtc_io.h"
#include "ulp_riscv.h"
#include "ulp_main.h"           /* generated: ulp_mbox_in, ulp_ccount, ... */
#include "ssd1306.h"

#define LED_GPIO   GPIO_NUM_15
#define OLED_SDA   11
#define OLED_SCL   12
#define OLED_ADDR  0x3C
#define ULP_MAGIC  0xC0DE5232u

/* ulp_main.h declares the variables as plain uint32_t.
 * The ULP changes them behind the compiler's back, so access them as volatile. */
#define ULP32(v)   (*(volatile uint32_t *)&(v))

static const char *TAG = "main";

extern const uint8_t ulp_main_bin_start[] asm("_binary_ulp_main_bin_start");
extern const uint8_t ulp_main_bin_end[]   asm("_binary_ulp_main_bin_end");

static void start_ulp(void)
{
    /* GPIO15 is RTC_GPIO15: hand it to the RTC domain */
    ESP_ERROR_CHECK(rtc_gpio_init(LED_GPIO));
    ESP_ERROR_CHECK(rtc_gpio_set_direction(LED_GPIO, RTC_GPIO_MODE_OUTPUT_ONLY));

    ESP_ERROR_CHECK(ulp_riscv_load_binary(ulp_main_bin_start,
                                          ulp_main_bin_end - ulp_main_bin_start));

    /* Parameters for the ULP: set after load, before run */
    ULP32(ulp_half_period_ms) = 500;

    ESP_ERROR_CHECK(ulp_riscv_run());
    ESP_LOGI(TAG, "ULP started");
}

/* Send a random 32-bit word to the ULP and check it returns the inverse. */
static bool mailbox_roundtrip(uint32_t *sent, uint32_t *got)
{
    uint32_t v = esp_random();
    uint32_t seq = ULP32(ulp_req_seq) + 1;

    ULP32(ulp_mbox_in) = v;        /* data first ...   */
    ULP32(ulp_req_seq) = seq;      /* ... then request */

    for (int i = 0; i < 50 && ULP32(ulp_ack_seq) != seq; i++) {
        vTaskDelay(1);
    }
    *sent = v;
    *got = ULP32(ulp_mbox_out);
    return ULP32(ulp_ack_seq) == seq && *got == (uint32_t)~v;
}

void app_main(void)
{
    esp_err_t oled = ssd1306_init(OLED_SDA, OLED_SCL, OLED_ADDR);
    if (oled != ESP_OK) {
        ESP_LOGE(TAG, "OLED not found at 0x%02X: %s", OLED_ADDR, esp_err_to_name(oled));
    }

    start_ulp();

    uint32_t ok = 0, err = 0, last_count = 0;
    char line[24];

    while (1) {
        uint32_t sent, got;
        if (mailbox_roundtrip(&sent, &got)) ok++; else err++;

        uint32_t stage = ULP32(ulp_stage);
        uint32_t led   = ULP32(ulp_led_state);
        uint32_t count = ULP32(ulp_blink_count);
        uint32_t cc    = ULP32(ulp_ccount);
        uint32_t magic = ULP32(ulp_magic);
        uint32_t gpio  = ULP32(ulp_rtc_gpio_in);

        ESP_LOGI(TAG, "stage=%" PRIu32 " led=%" PRIu32 " count=%" PRIu32
                 " ccount=0x%08" PRIX32 " magic=0x%08" PRIX32
                 " in=0x%08" PRIX32 " out=0x%08" PRIX32 " ok=%" PRIu32 " err=%" PRIu32 "%s",
                 stage, led, count, cc, magic, sent, got, ok, err,
                 (count == last_count && stage != 3) ? "  <-- ULP not running?" : "");
        last_count = count;

        if (oled == ESP_OK) {
            ssd1306_clear();
            ssd1306_text(0, 0, "ULP-RISC-V  32-bit");
            snprintf(line, sizeof(line), "stage %" PRIu32 "  LED %s", stage, led ? "ON" : "off");
            ssd1306_text(0, 1, line);
            snprintf(line, sizeof(line), "blinks %08" PRIX32, count);
            ssd1306_text(0, 2, line);
            snprintf(line, sizeof(line), "ccount %08" PRIX32, cc);
            ssd1306_text(0, 3, line);
            snprintf(line, sizeof(line), "magic  %08" PRIX32 " %s", magic,
                     magic == ULP_MAGIC ? "ok" : "--");
            ssd1306_text(0, 4, line);
            snprintf(line, sizeof(line), "in     %08" PRIX32, sent);
            ssd1306_text(0, 5, line);
            snprintf(line, sizeof(line), "out    %08" PRIX32 " %s", got,
                     got == (uint32_t)~sent ? "ok" : "ERR");
            ssd1306_text(0, 6, line);
            snprintf(line, sizeof(line), "ok%-6" PRIu32 "er%-3" PRIu32 "io%05" PRIX32,
                     ok, err, gpio >> 10);   /* RTC_GPIO_IN: pin bits start at bit 10 */
            ssd1306_text(0, 7, line);
            ssd1306_flush();
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
