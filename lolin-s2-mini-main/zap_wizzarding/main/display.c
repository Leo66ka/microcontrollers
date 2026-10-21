/*
 * OLED (SSD1306 128x64, 21 chars x 8 lines). What is shown is configured from
 * the app (settings_t.display): each enabled item takes one line, in a fixed
 * order; more than 8 lines -> pages that switch every few seconds.
 *
 * Power saving: the screen switches off after timeout_s and wakes up on the
 * selected events (a channel switched, load shedding started/ended) or from
 * the app.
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
#include "clock.h"
#include "display.h"
#include "net.h"
#include "serial_api.h"
#include "settings.h"
#include "ssd1306.h"
#include "zap.h"
#include "inverter.h"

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

static volatile bool s_oled_found;
static oled_cfg_t s_oled_applied;

bool display_oled_found(void)
{
    return s_oled_found;
}

/* OLED pins / address changed in the app: re-init on the new pins */
static void apply_hw(void)
{
    const settings_t *s = settings_get();
    if (memcmp(&s->oled, &s_oled_applied, sizeof(oled_cfg_t)) == 0) return;
    s_oled_applied = s->oled;
    if (s->oled.enabled) {
        s_oled = ssd1306_init((int)s->oled.sda, (int)s->oled.scl, (uint8_t)s->oled.addr) == ESP_OK;
        if (!s_oled) ESP_LOGE(TAG, "OLED not found (SDA GPIO%u, SCL GPIO%u, 0x%02X)", (unsigned)s->oled.sda,
                              (unsigned)s->oled.scl, (unsigned)s->oled.addr);
        s_cfg_changed = true;
        if (s_oled && !s_screen_on) ssd1306_power(false);
    } else {
        ssd1306_deinit();
        s_oled = false;
    }
    s_oled_found = s_oled;
}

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

static line_t *add(line_t *l, int *n, const char *text)
{
    if (*n >= 16) return NULL;
    line_t *x = &l[(*n)++];
    snprintf(x->text, sizeof(x->text), "%s", text);
    x->bar_col = -1;
    x->bar_fill = 0;
    return x;
}

static int build(line_t *l, const zap_brief_t *z, const net_info_t *ni)
{
    const settings_t *s = settings_get();
    const display_cfg_t *c = &s->display;
    char t[64];
    int n = 0;

    if (c->items & DISP_NAME) add(l, &n, s->name);

    if (c->items & DISP_POWER) {
        line_t *x;
        if (z->mv < 0) {
            add(l, &n, s->power.adc_pin ? "POWER --" : "POWER (no sensor)");
        } else {
            snprintf(t, sizeof(t), "%2d.%02dV %s", z->mv / 1000, (z->mv % 1000) / 10,
                     z->shed == 2 ? "SHED L+H" : z->shed == 1 ? "SHED LOW" : "OK");
            x = add(l, &n, t);
            /* bar: voltage between the high threshold (empty) and low + 2 V (full) */
            const zap_power_cfg_t *p = &s->power;
            if (x && p->low_mv) {
                int lo = p->high_mv ? (int)p->high_mv : (int)p->low_mv - 2000;
                int hi = (int)p->low_mv + 2000;
                x->bar_col = 15;
                x->bar_fill = hi > lo ? (z->mv - lo) * 1000 / (hi - lo) : 0;
            }
        }
    }

    if (c->items & DISP_INVERTER) {
        if (s->inverter.mode == INV_OFF) {
            add(l, &n, "INV off");
        } else if (!inverter_valid()) {
            add(l, &n, s->inverter.mode == INV_SIM ? "INV sim: waiting" : "INV no data");
        } else {
            int bv = inverter_get(GS_BAT_V);
            snprintf(t, sizeof(t), "PV%5dW BAT%3d.%dV", inverter_get(GS_PV1_W) + inverter_get(GS_PV2_W), bv / 10, bv % 10);
            add(l, &n, t);
            int dir = inverter_get(GS_BAT_DIR);
            snprintf(t, sizeof(t), "LD%5dW %3d%% %s%dA", inverter_get(GS_OUT_W), inverter_get(GS_BAT_CAP),
                     dir == 1 ? "+" : dir == 2 ? "-" : " ",
                     dir == 2 ? inverter_get(GS_BAT_DIS_A) : inverter_get(GS_BAT_CHG_A));
            add(l, &n, t);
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

    if (c->items & DISP_CHANNELS) {
        int any = 0;
        for (int i = 0; i < ZAP_MAX_CH; i++) {
            const zap_ch_cfg_t *ch = &s->ch[i];
            if (!ch->used) continue;
            any++;
            /* "Lamp        ON  H" : name, state, priority letter */
            snprintf(t, sizeof(t), "%-12.12s%-4s%c", ch->name,
                     z->on[i] ? "ON" : z->shed_ch[i] ? "SHD" : "off",
                     ch->priority == PRIO_ABSOLUTE ? 'A' : ch->priority == PRIO_HIGH ? 'H' : 'L');
            add(l, &n, t);
        }
        if (!any) add(l, &n, "no channels yet");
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

static void display_task(void *arg)
{
    memset(&s_oled_applied, 0xFF, sizeof(s_oled_applied));
    zap_brief_t prev = {0};
    bool first = true;
    int64_t last_page_us = esp_timer_get_time();
    s_last_wake_us = esp_timer_get_time();
    line_t lines[16];

    while (1) {
        apply_hw();
        const display_cfg_t *c = &settings_get()->display;
        int64_t now = esp_timer_get_time();
        zap_brief_t z;
        zap_brief(&z);
        net_info_t ni;
        net_get_info(&ni);

        /* --- wake-up events --- */
        if (!first) {
            bool channel = memcmp(z.on, prev.on, sizeof(z.on)) != 0;
            bool shed = z.shed != prev.shed;
            if ((channel && (c->wake & WAKE_CHANNEL)) || (shed && (c->wake & WAKE_SHED))) s_wake_req = true;
        }
        first = false;
        prev = z;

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

        int n = build(lines, &z, &ni);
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
