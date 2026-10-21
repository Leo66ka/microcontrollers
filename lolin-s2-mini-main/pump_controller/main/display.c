/*
 * OLED (SSD1306 128x64, 21 chars x 8 lines). What is shown is configured from
 * the app (settings_t.display): each enabled item takes one line, in a fixed
 * order; more than 8 lines -> pages that switch every few seconds.
 *
 * Power saving: the screen switches off after timeout_s and wakes up on the
 * selected events (pressure appeared = the hydrophore switched the pump off,
 * pump on/off, GPIO10 button) or from the app.
 */
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include <time.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "analog.h"
#include "clock.h"
#include "display.h"
#include "net.h"
#include "serial_api.h"
#include "settings.h"
#include "ssd1306.h"
#include "ulp_link.h"

#define LINES      8
#define COLS       21
#define PERIOD_MS  250
#define PAGE_MS    4000

static const char *TAG = "display";

typedef struct {
    char text[COLS + 1];
    int  bar_col;    /* -1 = no bar; else bar from this column to the right edge */
    int  bar_fill;   /* 0..1000 */
} line_t;

static bool s_oled;
static volatile bool s_screen_on = true;
static volatile bool s_wake_req;
static volatile bool s_cfg_changed = true;
static int64_t s_last_wake_us;
static int s_page, s_pages = 1;

void display_wake(void)
{
    s_wake_req = true;
}

void display_config_changed(void)
{
    s_cfg_changed = true;
    s_wake_req = true;
}

bool display_is_on(void)
{
    return s_screen_on;
}

static void fmt_dur(char *out, size_t n, uint32_t ms)
{
    uint32_t s = (ms + 999) / 1000;
    if (s < 3600) snprintf(out, n, "%" PRIu32 ":%02" PRIu32, s / 60, s % 60);
    else snprintf(out, n, "%" PRIu32 "h%02" PRIu32, s / 3600, (s / 60) % 60);
}

static line_t *add(line_t *l, int *n, const char *text)
{
    if (*n >= 16) return NULL;
    line_t *x = &l[(*n)++];
    snprintf(x->text, sizeof(x->text), "%s", text);
    x->bar_col = -1;
    x->bar_fill = 0;
    return x;
}

static int build(line_t *l, const pump_status_t *st, const net_info_t *ni)
{
    const settings_t *s = settings_get();
    const display_cfg_t *c = &s->display;
    char t[64], d[16];
    int n = 0;
    bool press = st->inputs & IN_PRESSURE_OK;

    if (c->items & DISP_NAME) add(l, &n, s->name);

    if (c->items & DISP_PUMP) {
        if (st->phase == PHASE_RUN) snprintf(t, sizeof(t), "PUMP ON (%s)", ulp_start_str(st->start_reason));
        else if (st->phase == PHASE_STOPPED) {
            const char *why = st->stop_reason == STOP_NO_PRESSURE ? "dry" :
                              st->stop_reason == STOP_MAX_RUN ? "max time" :
                              st->stop_reason == STOP_APP ? "app" :
                              st->stop_reason == STOP_LOW_LEVEL ? "low level" : "";
            snprintf(t, sizeof(t), "PUMP OFF: %s", why);
        } else snprintf(t, sizeof(t), "MODE OFF");
        add(l, &n, t);
    }

    if (c->items & DISP_BAR) {
        line_t *x = NULL;
        if (st->phase == PHASE_RUN) {
            if (press) {
                x = add(l, &n, "PRESS OK");
                if (x) { x->bar_col = 9; x->bar_fill = 1000; }
            } else {
                uint32_t check = st->active.check_ms ? st->active.check_ms : 1;
                uint32_t left = check > st->no_pressure_ms ? check - st->no_pressure_ms : 0;
                fmt_dur(d, sizeof(d), left);
                snprintf(t, sizeof(t), "OFF %s", d);
                x = add(l, &n, t);
                if (x) { x->bar_col = 9; x->bar_fill = (int)((uint64_t)left * 1000 / check); }
            }
        } else if (st->phase == PHASE_STOPPED) {
            if (st->pause_left_ms && st->active.pause_ms) {
                fmt_dur(d, sizeof(d), st->pause_left_ms);
                snprintf(t, sizeof(t), "RUN %s", d);
                x = add(l, &n, t);
                if (x) {
                    x->bar_col = 9;
                    x->bar_fill = 1000 - (int)((uint64_t)st->pause_left_ms * 1000 / st->active.pause_ms);
                }
            } else {
                add(l, &n, "WAIT START (GPIO10)");
            }
        }
    }

    if (c->items & DISP_CONN) {
        int usb = serial_api_usb_state();
        const char *u = usb == 2 ? "app" : usb == 1 ? "cab" : "--";
        if (ni->sta_connected) {
            /* signal % and internet: "WiFi 84% inet USB:app" */
            int in = net_internet_state();
            snprintf(t, sizeof(t), "WiFi%3d%% %s USB:%s", net_quality(ni->rssi),
                     in == 1 ? "inet" : in == 0 ? "NoNet" : "?", u);
        } else {
            snprintf(t, sizeof(t), "WiFi:%s USB:%s", ni->ap_active ? "AP" : "--", u);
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

    if (c->items & DISP_PIN14) add(l, &n, press ? "P14 pressure  YES" : "P14 pressure  no");
    if (c->items & DISP_PIN10) add(l, &n, (st->inputs & IN_FORCE_BTN) ? "P10 button    PRESS" : "P10 button    --");
    if (c->items & DISP_PIN15) add(l, &n, st->pump_on ? "P15 pump      ON" : "P15 pump      off");
    if (c->items & DISP_PIN8)  add(l, &n, (st->inputs & IN_STATE_ON) ? "P8  state     ON" : "P8  state     off");

    if (c->items & DISP_ADC13) {
        int raw, mv;
        line_t *x;
        if (analog_get(&raw, &mv)) {
            if (mv >= 0) snprintf(t, sizeof(t), "A13 %4dmV", mv);
            else snprintf(t, sizeof(t), "A13 %4d", raw);
            x = add(l, &n, t);
            if (x) { x->bar_col = 11; x->bar_fill = raw * 1000 / ANALOG_MAX_RAW; }
        } else {
            add(l, &n, "A13 --");
        }
    }

    if (c->items & DISP_LOGS) {
        char logs[4][48];
        int k = serial_api_last_logs(logs, (int)c->log_lines);
        for (int i = 0; i < k; i++) add(l, &n, logs[i]);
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

/* OLED and analog pins come from the settings and may change at any time (app). */
static oled_cfg_t s_oled_applied;
static int s_adc_applied = -1;
static volatile bool s_oled_found;

bool display_oled_found(void)
{
    return s_oled_found;
}

static void apply_hw(void)
{
    const settings_t *s = settings_get();
    if (memcmp(&s->oled, &s_oled_applied, sizeof(oled_cfg_t)) != 0) {
        s_oled_applied = s->oled;
        if (s->oled.enabled) {
            s_oled = ssd1306_init((int)s->oled.sda, (int)s->oled.scl, (uint8_t)s->oled.addr) == ESP_OK;
            if (!s_oled) ESP_LOGE(TAG, "OLED not found (SDA GPIO%u, SCL GPIO%u, 0x%02X)",
                                  (unsigned)s->oled.sda, (unsigned)s->oled.scl, (unsigned)s->oled.addr);
            else ESP_LOGI(TAG, "OLED on SDA GPIO%u, SCL GPIO%u", (unsigned)s->oled.sda, (unsigned)s->oled.scl);
            s_cfg_changed = true;
        } else {
            ssd1306_deinit();
            s_oled = false;
        }
        s_oled_found = s_oled;
    }
    if ((int)s->pins.adc != s_adc_applied) {
        s_adc_applied = (int)s->pins.adc;
        analog_init(s_adc_applied);
    }
}

static void display_task(void *arg)
{
    memset(&s_oled_applied, 0xFF, sizeof(s_oled_applied));
    apply_hw();

    uint32_t prev_inputs = 0, prev_pump = 0;
    bool first = true;
    int64_t last_page_us = esp_timer_get_time();
    s_last_wake_us = esp_timer_get_time();
    line_t lines[16];

    while (1) {
        apply_hw();
        const display_cfg_t *c = &settings_get()->display;
        int64_t now = esp_timer_get_time();
        pump_status_t st;
        ulp_link_status(&st);
        net_info_t ni;
        net_get_info(&ni);
        analog_poll();
        {
            int raw, mv;
            if (analog_get(&raw, &mv) && mv >= 0) ulp_link_feed_adc((uint32_t)mv);   /* low-level condition */
        }

        /* --- wake-up events --- */
        if (!first) {
            bool pressure_up = (st.inputs & IN_PRESSURE_OK) && !(prev_inputs & IN_PRESSURE_OK);
            bool button = (st.inputs & IN_FORCE_BTN) && !(prev_inputs & IN_FORCE_BTN);
            bool pump = st.pump_on != prev_pump;
            if ((pressure_up && (c->wake & WAKE_PRESSURE)) || (pump && (c->wake & WAKE_PUMP)) ||
                (button && (c->wake & WAKE_BUTTON))) {
                s_wake_req = true;
            }
        }
        first = false;
        prev_inputs = st.inputs;
        prev_pump = st.pump_on;

        if (s_cfg_changed && s_oled) {
            s_cfg_changed = false;
            ssd1306_contrast((uint8_t)c->contrast);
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

        /* --- pages --- */
        if (now - last_page_us > PAGE_MS * 1000LL) {
            last_page_us = now;
            s_page++;
        }

        int n = build(lines, &st, &ni);
        render(lines, n);   /* also while off: the app preview stays live */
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
    cJSON_AddNumberToObject(o, "page", s_page + 1);
    cJSON_AddNumberToObject(o, "pages", s_pages);
    cJSON_AddNumberToObject(o, "width", 128);
    cJSON_AddNumberToObject(o, "height", 64);
    cJSON_AddStringToObject(o, "fb", (const char *)b64);   /* page-major: byte = 8 vertical pixels */
}
