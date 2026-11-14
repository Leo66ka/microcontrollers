/*
 * OLED (SSD1306 on the preset's I2C pin entry): name, connection, IP, time and
 * Wi-Fi, the signals marked "show". Pages flip every page_s; the brightness
 * fades from `contrast` to `dim_level` over dim_s, the screen sleeps after the
 * timeout and wakes when a shown signal changes (or only when an on/off signal
 * flips, wake_on "switch") and on any command from the app. The LCD module
 * follows the same brightness (display_brightness) with its PWM backlight.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "health.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "cfg.h"
#include "clock.h"
#include "display.h"
#include "hw.h"
#include "net.h"
#include "serial_api.h"
#include "settings.h"
#include "sig.h"
#include "ssd1306.h"

#define LINES      8
#define COLS       21
#define PERIOD_MS  250
#define MAX_LINES  (6 + CFG_MAX_SIGNALS)

static const char *TAG = "display";

typedef struct {
    char text[64];   /* UTF-8: up to 21 characters */
    int  bar_col;
    int  bar_fill;
} line_t;

static bool s_oled;
static volatile bool s_screen_on = true;
static volatile bool s_wake_req;
static volatile bool s_cfg_changed = true;
static volatile bool s_oled_found;
static int64_t s_last_wake_us;
static volatile float s_bright = 1;   /* 0..1 of full brightness, 0 = screen off */
static int s_page, s_pages = 1;
static int s_addr = -1;
static uint32_t s_retry;

bool display_oled_found(void) { return s_oled_found; }
void display_wake(void) { s_wake_req = true; }
void display_config_changed(void) { s_cfg_changed = true; s_wake_req = true; }
bool display_is_on(void) { return s_screen_on; }
float display_brightness(void) { return s_bright; }

/* the I2C pin entry of the preset moved / appeared / went away, or the screen's address changed */
static uint32_t s_gen = UINT32_MAX;
static void apply_hw(void)
{
    const cfg_t *c = cfg_get();
    int addr = -1;
    for (int i = 0; c && i < c->npins; i++) {
        if (c->pins[i].type == PIN_I2C && !strcmp(c->pins[i].device, "ssd1306")) addr = c->pins[i].addr;
    }
    uint32_t gen = hw_i2c_generation();
    if (addr == s_addr && gen == s_gen && (s_oled || addr < 0 || ++s_retry % 40)) return;   /* retry every 10 s */
    s_addr = addr;
    s_gen = gen;
    if (addr >= 0 && hw_i2c_bus()) {
        s_oled = ssd1306_init((uint8_t)addr) == ESP_OK;
        if (!s_oled && !s_retry) ESP_LOGW(TAG, "OLED not found at 0x%02X", addr);
        s_cfg_changed = true;
        if (s_oled && !s_screen_on) ssd1306_power(false);
    } else {
        ssd1306_deinit();
        s_oled = false;
    }
    s_oled_found = s_oled;
}

/* first max_chars characters of a UTF-8 string, padded with spaces to max_chars */
static void utf8_cut(char *dst, size_t size, const char *src, int max_chars)
{
    size_t o = 0;
    int chars = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && chars < max_chars;) {
        int n = *p >= 0xE0 ? 3 : *p >= 0xC0 ? 2 : 1;
        if (o + (size_t)n >= size) break;
        for (int k = 0; k < n && p[k]; k++) dst[o++] = (char)p[k];
        p += n;
        chars++;
    }
    while (chars++ < max_chars && o + 1 < size) dst[o++] = ' ';
    dst[o] = 0;
}

static line_t *add(line_t *l, int *n, const char *text)
{
    if (*n >= MAX_LINES) return NULL;
    line_t *x = &l[(*n)++];
    snprintf(x->text, sizeof(x->text), "%s", text);
    x->bar_col = -1;
    return x;
}

static int build(line_t *l, const net_info_t *ni)
{
    const settings_t *s = settings_get();
    const display_cfg_t *c = &s->display;
    char t[96];
    int n = 0;
    if (c->items & DISP_NAME) add(l, &n, s->name);
    if (c->items & DISP_SIGNALS) {
        const cfg_t *cf = cfg_get();
        for (int i = 0; cf && i < cf->nsignals; i++) {
            const sig_cfg_t *sg = &cf->signals[i];
            if (!sg->show) continue;
            char name[40];
            utf8_cut(name, sizeof(name), sg->name, 10);
            if (sg->is_value) snprintf(t, sizeof(t), "%s %.*f%s", name, sg->decimals > 2 ? 2 : sg->decimals, sig_value(i), sg->unit);
            else snprintf(t, sizeof(t), "%s %s", name, sig_on(i) ? "ON" : "off");
            add(l, &n, t);
        }
    }
    if (c->items & DISP_CONN) {
        int usb = serial_api_usb_state();
        const char *u = usb == 2 ? "app" : usb == 1 ? "cab" : "--";
        if (ni->sta_connected) {
            int in = net_internet_state();
            snprintf(t, sizeof(t), "WiFi%3d%% %s USB:%s", net_quality(ni->rssi), in == 1 ? "inet" : in == 0 ? "NoNet" : "?", u);
        } else {
            snprintf(t, sizeof(t), "WiFi:%s USB:%s", ni->ap_active ? "AP" : "--", u);
        }
        add(l, &n, t);
    }
    if (c->items & DISP_WIFI) {
        if (ni->sta_connected) {
            char ssid[48];
            utf8_cut(ssid, sizeof(ssid), ni->cur_ssid, 13);
            snprintf(t, sizeof(t), "%s %ddBm", ssid, ni->rssi);
        } else if (ni->cur_ssid[0]) {
            snprintf(t, sizeof(t), "%.14s ...", ni->cur_ssid);
        } else {
            snprintf(t, sizeof(t), "WiFi --");
        }
        add(l, &n, t);
    }
    if (c->items & DISP_IP) {
        if (ni->sta_connected) snprintf(t, sizeof(t), "IP %s", ni->sta_ip);
        else if (ni->ap_active) snprintf(t, sizeof(t), "AP %s", ni->ap_ssid);
        else snprintf(t, sizeof(t), "IP --");
        add(l, &n, t);
    }
    if (c->items & DISP_TIME) {
        if (clock_valid()) {
            time_t now = time(NULL);
            struct tm tm;
            localtime_r(&now, &tm);
            strftime(t, sizeof(t), "%d.%m.%y  %H:%M:%S", &tm);
        } else {
            snprintf(t, sizeof(t), "time not set");
        }
        add(l, &n, t);
    }
    if (n == 0) add(l, &n, "(nothing selected)");
    return n;
}

static void render(const line_t *l, int n)
{
    s_pages = (n + LINES - 1) / LINES;
    if (s_page >= s_pages) s_page = 0;
    ssd1306_clear();
    for (int i = 0; i < LINES; i++) {
        int k = s_page * LINES + i;
        if (k >= n) break;
        ssd1306_text(0, i, l[k].text);
        if (l[k].bar_col >= 0) ssd1306_bar(l[k].bar_col, i, 128 - l[k].bar_col * 6, l[k].bar_fill);
    }
}

static void display_task(void *arg)
{
    EXT_RAM_BSS_ATTR static line_t lines[MAX_LINES];
    int64_t last_page_us = esp_timer_get_time();
    s_last_wake_us = last_page_us;
    uint32_t seen = sig_changes(), seen_sw = sig_switches();
    int level = -1;   /* contrast now on the OLED */
    while (1) {
        health_beat(HB_DISPLAY);
        apply_hw();
        const display_cfg_t *c = &settings_get()->display;
        int64_t now = esp_timer_get_time();
        net_info_t ni;
        net_get_info(&ni);

        uint32_t ch = sig_changes(), sw = sig_switches();
        if (ch != seen) {
            seen = ch;
            if (c->wake_on_change == WAKE_ANY) s_wake_req = true;
        }
        if (sw != seen_sw) {
            seen_sw = sw;
            if (c->wake_on_change == WAKE_SWITCH) s_wake_req = true;
        }
        if (s_cfg_changed) {
            s_cfg_changed = false;
            level = -1;
        }
        if (s_wake_req) {
            s_wake_req = false;
            s_last_wake_us = now;
            if (!s_screen_on) {
                s_screen_on = true;
                if (s_oled) ssd1306_power(true);
            }
        }
        if (c->timeout_s && s_screen_on && now - s_last_wake_us > (int64_t)c->timeout_s * 1000000) {
            s_screen_on = false;
            if (s_oled) ssd1306_power(false);
        }
        /* brightness: contrast right after a wake, then down to dim_level over dim_s */
        int want = (int)c->contrast;
        if (c->dim_s && (int)c->dim_level < want) {
            int64_t t = now - s_last_wake_us, span = (int64_t)c->dim_s * 1000000;
            want = t >= span ? (int)c->dim_level
                             : want - (int)((want - (int)c->dim_level) * t / span);
        }
        s_bright = !s_screen_on ? 0 : c->contrast ? (float)want / (float)c->contrast : 1;
        if (want != level) {
            level = want;
            if (s_oled) ssd1306_contrast((uint8_t)want);
        }
        if (now - last_page_us > (int64_t)(c->page_s ? c->page_s : 4) * 1000000LL) {
            last_page_us = now;
            s_page++;
        }
        int n = build(lines, &ni);
        render(lines, n);
        if (s_oled && s_screen_on) ssd1306_flush();
        vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
    }
}

void display_start(void)
{
    xTaskCreate(display_task, "display", 6144, NULL, 3, NULL);
}

void display_screen_json(cJSON *o)
{
    static unsigned char b64[1400];
    size_t olen = 0;
    mbedtls_base64_encode(b64, sizeof(b64), &olen, ssd1306_framebuffer(), 128 * 64 / 8);
    b64[olen] = 0;
    cJSON_AddBoolToObject(o, "on", s_screen_on);
    cJSON_AddBoolToObject(o, "found", s_oled_found);
    cJSON_AddNumberToObject(o, "page", s_page + 1);
    cJSON_AddNumberToObject(o, "pages", s_pages);
    cJSON_AddNumberToObject(o, "width", 128);
    cJSON_AddNumberToObject(o, "height", 64);
    cJSON_AddStringToObject(o, "fb", (const char *)b64);
}

/* everything the screen shows (all pages), one line per row; the first line is the name */
int display_text(char *out, size_t size)
{
    EXT_RAM_BSS_ATTR static line_t lines[MAX_LINES];
    net_info_t ni;
    net_get_info(&ni);
    int n = build(lines, &ni);
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < n && o + 1 < size; i++) {
        int w = snprintf(out + o, size - o, "%s%s", i ? "\n" : "", lines[i].text);
        if (w < 0) break;
        o += (size_t)w;
    }
    if (o >= size) o = size - 1;
    out[o] = 0;
    return (int)o;
}
