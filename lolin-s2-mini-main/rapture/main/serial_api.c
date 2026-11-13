/*
 * USB link (TinyUSB CDC-ACM): logs + JSON API over the USB cable.
 *
 * We use our own USB stack instead of the ROM USB console, because the ROM
 * console reboots the chip whenever the host drops RTS (e.g. when a port is
 * closed) and loses output after reconnects.
 *
 * Protocol: the host writes one JSON object per line; the reply is one line
 * starting with "@TOR ". Every other line is a log line.
 *
 * Flashing: opening the port at 1200 baud (or the "bootloader" API command)
 * reboots into the ROM download mode, see flash.sh.
 *
 * Classic ESP32 (no USB in the chip): the same lines go over UART0, through the
 * board's USB-UART bridge (CP2102 / CH340), 115200 baud. esptool resets the
 * chip into the ROM loader itself (DTR / RTS); "bootloader" just restarts.
 */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include "health.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"
#if CONFIG_TINYUSB_CDC_ENABLED
/* S2 / S3: our own USB device (TinyUSB CDC) */
#define USE_TINYUSB 1
#define USE_UART 0
#include "soc/rtc_cntl_reg.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_cdc_acm.h"
#elif CONFIG_IDF_TARGET_ESP32
/* classic ESP32: UART0 through the board's USB-UART bridge */
#define USE_TINYUSB 0
#define USE_UART 1
#include "driver/uart.h"
#include "esp_timer.h"
#define CON_UART UART_NUM_0
#else
/* C3 / C6: the chip's built-in USB-Serial-JTAG (also used by the ROM for flashing) */
#define USE_TINYUSB 0
#define USE_UART 0
#include "driver/usb_serial_jtag.h"
#if CONFIG_IDF_TARGET_ESP32C6
#include "soc/lp_aon_reg.h"
#else
#include "soc/rtc_cntl_reg.h"
#endif
#endif
#include "esp_attr.h"
#include "api.h"
#include "serial_api.h"

#define LINE_MAX_LEN (64 * 1024)   /* a whole preset with images fits; grown on demand */
#if USE_TINYUSB
#define CDC          TINYUSB_CDC_ACM_0
#endif

static SemaphoreHandle_t s_tx_lock;
static QueueHandle_t s_lines;          /* char* lines (malloc'd) from the host */
static char *s_rx_line;
static size_t s_rx_cap;
static size_t s_rx_len;
static bool s_rx_overflow;

/* ------------------------------------------------------------------ TX */

#if USE_TINYUSB
static void usb_write(const char *data, size_t len)
{
    /* Mounted but no program has the port open (DTR off): nobody reads, the FIFO
     * fills up and every log line would wait in the flush below. Drop, never block. */
    if (!tud_cdc_n_connected(CDC)) return;
    /* A log line written from inside this function (TinyUSB logs "Flush failed"
     * when the flush below times out) comes back here while we hold the lock:
     * waiting for it would deadlock this task and then every task that logs
     * (the OTA update hung this way and the task watchdog rebooted the board). */
    if (xSemaphoreGetMutexHolder(s_tx_lock) == xTaskGetCurrentTaskHandle()) return;
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    while (len > 0) {
        size_t n = tinyusb_cdcacm_write_queue(CDC, (const uint8_t *)data, len);
        if (n == 0) {
            /* FIFO full: give the host a moment, then drop the rest */
            if (tinyusb_cdcacm_write_flush(CDC, pdMS_TO_TICKS(20)) != ESP_OK) break;
            n = tinyusb_cdcacm_write_queue(CDC, (const uint8_t *)data, len);
            if (n == 0) break;
        }
        data += n;
        len -= n;
    }
    tinyusb_cdcacm_write_flush(CDC, 0);
    xSemaphoreGive(s_tx_lock);
}
#elif USE_UART
static void usb_write(const char *data, size_t len)
{
    /* the bridge drains 11.5 KB/s whether anyone listens or not: never wait,
     * drop what does not fit (also when a log line comes from inside here) */
    if (xSemaphoreGetMutexHolder(s_tx_lock) == xTaskGetCurrentTaskHandle()) return;
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    size_t room = 0;
    if (uart_get_tx_buffer_free_size(CON_UART, &room) == ESP_OK && room >= len) {
        uart_write_bytes(CON_UART, data, len);
    }
    xSemaphoreGive(s_tx_lock);
}
#else
static void usb_write(const char *data, size_t len)
{
    if (!usb_serial_jtag_is_connected()) return;   /* nobody listens: drop, never block */
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    usb_serial_jtag_write_bytes(data, len, pdMS_TO_TICKS(20));
    xSemaphoreGive(s_tx_lock);
}
#endif

/* Last log lines for the OLED ("I tag: message", without timestamp) */
#define LOG_RING 24
static char s_log_ring[LOG_RING][100];   /* internal RAM: logs come also while the flash cache is off */
static int s_log_head;
static char s_log_cur[100];
static size_t s_log_cur_len;
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;

static void log_capture(const char *s, size_t len)
{
    taskENTER_CRITICAL(&s_log_mux);
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '\n') {
            s_log_cur[s_log_cur_len] = 0;
            /* "I (12345) tag: msg" -> "I tag: msg" */
            const char *line = s_log_cur;
            char out[100];
            const char *ts = strstr(line, ") ");
            if (line[0] && line[1] == ' ' && line[2] == '(' && ts) {
                snprintf(out, sizeof(out), "%c %s", line[0], ts + 2);
            } else {
                snprintf(out, sizeof(out), "%s", line);
            }
            if (out[0]) {
                strcpy(s_log_ring[s_log_head], out);
                s_log_head = (s_log_head + 1) % LOG_RING;
            }
            s_log_cur_len = 0;
        } else if (c == '\033') {
            /* skip ANSI colour codes: ESC [ ... m */
            while (i + 1 < len && s[i] != 'm') i++;
        } else if (c != '\r' && s_log_cur_len < sizeof(s_log_cur) - 1) {
            s_log_cur[s_log_cur_len++] = c;
        }
    }
    taskEXIT_CRITICAL(&s_log_mux);
}

int serial_api_last_logs(char out[][100], int max)
{
    if (max > LOG_RING) max = LOG_RING;
    int n = 0;
    taskENTER_CRITICAL(&s_log_mux);
    for (int i = LOG_RING - max; i < LOG_RING; i++) {
        const char *l = s_log_ring[(s_log_head + i) % LOG_RING];
        if (l[0]) strcpy(out[n++], l);
    }
    taskEXIT_CRITICAL(&s_log_mux);
    return n;
}

#if USE_UART
static volatile int64_t s_last_cmd_us;   /* a UART cannot tell whether a program listens */
#endif

int serial_api_usb_state(void)
{
#if USE_TINYUSB
    if (!tud_mounted()) return 0;
    return tud_cdc_n_connected(0) ? 2 : 1;
#elif USE_UART
    /* "app" while commands come (the app polls every few seconds), else unknown */
    return s_last_cmd_us && esp_timer_get_time() - s_last_cmd_us < 30000000LL ? 2 : 0;
#else
    return usb_serial_jtag_is_connected() ? 2 : 0;
#endif
}

static int log_vprintf(const char *fmt, va_list args)
{
    char buf[256];
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    if (n < 0) return n;
    size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    log_capture(buf, len);
    usb_write(buf, len);
    return n;
}

/* ------------------------------------------------------------------ RX */

/* bytes from the host -> lines -> the serial task */
static void rx_feed(const uint8_t *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = (char)buf[i];
        if (c == '\r' || c == '\n') {
            if (s_rx_len > 0 && !s_rx_overflow && s_rx_line) {
                s_rx_line[s_rx_len] = 0;
                char *line = strdup(s_rx_line);
                if (line && xQueueSend(s_lines, &line, 0) != pdTRUE) free(line);
            }
            s_rx_len = 0;
            s_rx_overflow = false;
        } else if (s_rx_len < LINE_MAX_LEN - 1) {
            if (s_rx_len + 1 >= s_rx_cap) {
                size_t cap = s_rx_cap ? s_rx_cap * 2 : 1024;
                if (cap > LINE_MAX_LEN) cap = LINE_MAX_LEN;
                char *nb = realloc(s_rx_line, cap);
                if (!nb) { s_rx_overflow = true; continue; }
                s_rx_line = nb;
                s_rx_cap = cap;
            }
            s_rx_line[s_rx_len++] = c;
        } else {
            s_rx_overflow = true;
        }
    }
}

#if USE_TINYUSB
static void on_rx(int itf, cdcacm_event_t *event)
{
    uint8_t buf[64];
    size_t n = 0;
    while (tinyusb_cdcacm_read(itf, buf, sizeof(buf), &n) == ESP_OK && n > 0) rx_feed(buf, n);
}
#elif USE_UART
static void uart_rx_task(void *arg)
{
    uint8_t buf[128];
    while (1) {
        int n = uart_read_bytes(CON_UART, buf, sizeof(buf), pdMS_TO_TICKS(50));
        if (n > 0) rx_feed(buf, (size_t)n);
    }
}
#else
static void jtag_rx_task(void *arg)
{
    uint8_t buf[128];
    while (1) {
        int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(50));
        if (n > 0) rx_feed(buf, (size_t)n);
    }
}
#endif

#if USE_TINYUSB
static void reboot_to_download_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(100));
    serial_api_reboot_to_bootloader();
}

/* Arduino-style "1200 baud touch": host opens the port at 1200 -> bootloader */
static void on_line_coding(int itf, cdcacm_event_t *event)
{
    if (event->line_coding_changed_data.p_line_coding->bit_rate == 1200) {
        xTaskCreate(reboot_to_download_task, "to_dl", 2048, NULL, 10, NULL);
    }
}
#endif

void serial_api_reboot_to_bootloader(void)
{
#if USE_UART
    /* no way to enter the ROM loader from software here: esptool does it with
     * DTR / RTS of the USB-UART bridge. A plain restart. */
    ESP_LOGW("usb", "ESP32: flash with esptool (it resets the chip itself); restarting");
    health_stop_watch();
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_restart();
#endif
    ESP_LOGW("usb", "rebooting into ROM download mode for flashing (outputs are held)");
    health_stop_watch();   /* the ROM loader does not feed the ULP watchdog */
    vTaskDelay(pdMS_TO_TICKS(50));
#if USE_TINYUSB
    tinyusb_driver_uninstall();   /* host sees a clean disconnect */
#if CONFIG_IDF_TARGET_ESP32S3
    /* the S3 ROM download mode talks over the USB-Serial-JTAG: switch the USB PHY back to it */
    CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL);
#endif
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
#elif CONFIG_IDF_TARGET_ESP32C6
    REG_WRITE(LP_AON_SYS_CFG_REG, LP_AON_FORCE_DOWNLOAD_BOOT);
#elif USE_UART
    /* not reached */
#else
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
#endif
    esp_restart();
}

static void serial_task(void *arg)
{
    while (1) {
        char *line;
        if (xQueueReceive(s_lines, &line, portMAX_DELAY) != pdTRUE) continue;
        if (line[0] == '{') {
#if USE_UART
            s_last_cmd_us = esp_timer_get_time();
#endif
            char *out = api_handle(line, "usb");
            if (out) {
                size_t len = strlen(out);
                char *msg = malloc(len + 8);
                if (msg) {
                    memcpy(msg, "\n@TOR ", 6);
                    memcpy(msg + 6, out, len);
                    msg[len + 6] = '\n';
                    usb_write(msg, len + 7);
                    free(msg);
                }
                free(out);
            }
        }
        free(line);
    }
}

void serial_api_start(void)
{
    s_tx_lock = xSemaphoreCreateMutex();
    s_lines = xQueueCreate(8, sizeof(char *));

#if USE_TINYUSB
    const tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));

    const tinyusb_config_cdcacm_t acm = {
        .cdc_port = CDC,
        .callback_rx = on_rx,
        .callback_line_coding_changed = on_line_coding,
    };
    ESP_ERROR_CHECK(tinyusb_cdcacm_init(&acm));
#elif USE_UART
    ESP_ERROR_CHECK(uart_driver_install(CON_UART, 2048, 4096, 0, NULL, 0));
    xTaskCreate(uart_rx_task, "uart_rx", 3072, NULL, 5, NULL);
#else
    usb_serial_jtag_driver_config_t jc = {.tx_buffer_size = 4096, .rx_buffer_size = 2048};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&jc));
    xTaskCreate(jtag_rx_task, "usb_rx", 3072, NULL, 5, NULL);
#endif

    esp_log_set_vprintf(log_vprintf);   /* all ESP_LOG output goes to USB from now on */
    xTaskCreate(serial_task, "serial_api", 6144, NULL, 5, NULL);
}
