/*
 * Hang protection.
 *
 * - The signal, display, network monitor and LED tasks call health_beat() in
 *   their loops. A supervisor (priority 1, just above idle) checks them every
 *   second; one silent too long -> the reason and the last log lines are kept
 *   in RTC memory and the chip restarts.
 * - The supervisor feeds the task watchdog (20 s, panic -> restart). A task
 *   that hogs the CPU starves the supervisor and the idle task: the watchdog
 *   interrupt notes which task was running, then restarts the chip.
 * - S2 / S3: the supervisor also feeds the ULP. If the main CPU is silent for
 *   60 s (even the watchdog failed), the ULP resets the chip.
 *
 * RTC memory survives these restarts (not a power cut or the reset button).
 */
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "health.h"
#include "serial_api.h"
#if CONFIG_ULP_COPROC_ENABLED
#include "ulp_link.h"
#endif

static const char *TAG = "health";

#define LOG_N      8
#define LOG_W      96
#define MAGIC_BASE 0x48454C31u   /* "HEL1"; the layout size is mixed in below */
#define TWDT_MS    20000
#define ULP_MS     60000
#define ULP_OTA_MS 180000

typedef struct {
    char     state[120];         /* uptime, memory, task beat ages: the last second before */
    char     reason[120];
    uint32_t uptime_s;
    uint32_t count;              /* hangs since power-on */
    char     log[LOG_N][LOG_W];
} report_t;

/* RTC memory: kept through software / watchdog restarts */
static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    char     pending[120];       /* written right before a restart */
    uint32_t pending_up_s;
    char     live[LOG_N][LOG_W]; /* last log lines, refreshed every second */
    char     live_state[120];    /* same moment: uptime, memory, beat ages */
    report_t last;               /* the last hang, shown in the app */
    uint32_t has_last;
} s_rtc;

/* old data of another layout (after an update) never passes as a report */
#define MAGIC (MAGIC_BASE ^ (uint32_t)sizeof(s_rtc))

static const char *const NAMES[HB_COUNT] = {"сигналы (sig)", "экран (display)", "сеть (net_mon)", "ленты (fx)"};
static const uint32_t LIMIT_MS[HB_COUNT] = {15000, 30000, 60000, 15000};   /* net: DNS + probes take time */
static volatile TickType_t s_beat[HB_COUNT];   /* 0 = task not started */
static bool s_ulp;

void health_beat(health_task_t t)
{
    TickType_t now = xTaskGetTickCount();
    s_beat[t] = now ? now : 1;
}

static void copy_logs(char dst[LOG_N][LOG_W])
{
    char lines[LOG_N][100];
    int n = serial_api_last_logs(lines, LOG_N);
    memset(dst, 0, LOG_N * LOG_W);
    for (int i = 0; i < n; i++) {
        snprintf(dst[i], LOG_W, "%s", lines[i]);
        size_t l = strlen(dst[i]);   /* cut at a whole UTF-8 letter */
        if (strlen(lines[i]) > l) {
            while (l && ((unsigned char)lines[i][l] & 0xC0) == 0x80) l--;
            dst[i][l] = 0;
        }
    }
}

static uint32_t uptime_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000); }

/* runs in the task watchdog interrupt, right before the restart */
void esp_task_wdt_isr_user_handler(void)
{
    int n = snprintf(s_rtc.pending, sizeof(s_rtc.pending), "процессор занят задачей");
    for (int c = 0; c < CONFIG_FREERTOS_NUMBER_OF_CORES && n < (int)sizeof(s_rtc.pending); c++) {
        TaskHandle_t h = xTaskGetCurrentTaskHandleForCore(c);
        n += snprintf(s_rtc.pending + n, sizeof(s_rtc.pending) - n, "%s «%s»", c ? "," : "", h ? pcTaskGetName(h) : "?");
    }
    s_rtc.pending_up_s = uptime_s();
    s_rtc.magic = MAGIC;
}

static void snapshot_state(TickType_t now);

static void restart_for(const char *why)
{
    snprintf(s_rtc.pending, sizeof(s_rtc.pending), "%s", why);
    s_rtc.pending_up_s = uptime_s();
    copy_logs(s_rtc.live);
    snapshot_state(xTaskGetTickCount());
    s_rtc.magic = MAGIC;
    ESP_LOGE(TAG, "%s: restarting", why);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

/* "320 с · память 81 КБ (блок 26) · сигналы 0.0 экран 0.3 сеть 1.2 ленты 0.0 с" */
static void snapshot_state(TickType_t now)
{
    static const char *const SHORT[HB_COUNT] = {"сигналы", "экран", "сеть", "ленты"};
    char *p = s_rtc.live_state;
    size_t n = sizeof(s_rtc.live_state);
    int w = snprintf(p, n, "%u с · память %u КБ (блок %u)", (unsigned)uptime_s(),
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
    for (int t = 0; t < HB_COUNT && w > 0 && (size_t)w < n; t++) {
        if (!s_beat[t]) continue;
        int32_t d = (int32_t)(now - s_beat[t]);
        unsigned ms = d > 0 ? (unsigned)d * portTICK_PERIOD_MS : 0;
        w += snprintf(p + w, n - w, " · %s %u.%u", SHORT[t], ms / 1000, ms % 1000 / 100);
    }
}

static void supervisor(void *arg)
{
    esp_task_wdt_add(NULL);
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        TickType_t now = xTaskGetTickCount();
        for (int t = 0; t < HB_COUNT; t++) {
            TickType_t b = s_beat[t];
            /* signed: the task may beat after `now` was read (b > now); unsigned
             * that was ~49 days of "silence" and a needless restart */
            if (b && (int32_t)(now - b) > (int32_t)pdMS_TO_TICKS(LIMIT_MS[t])) {
                char why[100];
                snprintf(why, sizeof(why), "завис: %s, молчит %u с", NAMES[t], (unsigned)((now - b) * portTICK_PERIOD_MS / 1000));
                restart_for(why);
            }
        }
        copy_logs(s_rtc.live);   /* what led to a hang, if the ULP has to reset the chip */
        snapshot_state(now);
        esp_task_wdt_reset();
#if CONFIG_ULP_COPROC_ENABLED
        if (s_ulp) ulp_link_feed_main();
#endif
    }
}

/* the reason of this boot, from what the last run left in RTC memory */
static void take_report(void)
{
    esp_reset_reason_t rr = esp_reset_reason();
    bool kept = rr != ESP_RST_POWERON && rr != ESP_RST_EXT && rr != ESP_RST_BROWNOUT && rr != ESP_RST_UNKNOWN;
    if (!kept || s_rtc.magic != MAGIC || s_rtc.has_last > 1) {
        memset(&s_rtc, 0, sizeof(s_rtc));
        s_rtc.magic = MAGIC;
        return;
    }
    char why[120] = "";
    uint32_t up = s_rtc.pending_up_s;
#if CONFIG_ULP_COPROC_ENABLED
    uint32_t ulp_resets = ulp_link_wdt_fired();
#else
    uint32_t ulp_resets = 0;
#endif
    if (s_rtc.pending[0]) {
        snprintf(why, sizeof(why), "%s", s_rtc.pending);
    } else if (ulp_resets) {
        snprintf(why, sizeof(why), "ULP: основное ядро не отвечало %u с, чип перезапущен", ULP_MS / 1000);
        up = 0;
    } else if (rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT) {
        snprintf(why, sizeof(why), "сбой программы (%s)",
                 rr == ESP_RST_PANIC ? "ошибка" : rr == ESP_RST_INT_WDT ? "прерывания зависли" : "сторожевой таймер");
        up = 0;
    }
    if (why[0]) {
        report_t *r = &s_rtc.last;
        uint32_t count = s_rtc.has_last ? r->count : 0;
        snprintf(r->reason, sizeof(r->reason), "%s", why);
        r->uptime_s = up;
        r->count = count + 1;
        memcpy(r->log, s_rtc.live, sizeof(r->log));
        snprintf(r->state, sizeof(r->state), "%s", s_rtc.live_state);
        s_rtc.has_last = 1;
        ESP_LOGW(TAG, "last run ended: %s", why);
    }
    s_rtc.pending[0] = 0;
    s_rtc.pending_up_s = 0;
}

void health_start(void)
{
#if CONFIG_ULP_COPROC_ENABLED
    ulp_link_init();   /* the ULP knows whether it reset the chip */
    ulp_link_apply_pending();
#endif
    take_report();
    esp_task_wdt_config_t wc = {
        .timeout_ms = TWDT_MS,
        .idle_core_mask = (1u << CONFIG_FREERTOS_NUMBER_OF_CORES) - 1,
        .trigger_panic = true,
    };
    if (esp_task_wdt_reconfigure(&wc) != ESP_OK) esp_task_wdt_init(&wc);
    xTaskCreate(supervisor, "health", 3072, NULL, 1, NULL);
#if CONFIG_ULP_COPROC_ENABLED
    s_ulp = true;
    ulp_link_set_wdt(ULP_MS);
#endif
    ESP_LOGI(TAG, "watchdogs: tasks %u s, ULP %s", TWDT_MS / 1000, s_ulp ? "60 s" : "none");
}

void health_long_job(bool on)
{
#if CONFIG_ULP_COPROC_ENABLED
    if (s_ulp) ulp_link_set_wdt(on ? ULP_OTA_MS : ULP_MS);
#endif
}

void health_stop_watch(void)
{
#if CONFIG_ULP_COPROC_ENABLED
    if (s_ulp) ulp_link_set_wdt(0);
#endif
}

void health_clear(void)
{
    s_rtc.has_last = 0;
    memset(&s_rtc.last, 0, sizeof(s_rtc.last));
}

/* RTC memory may hold junk: only printable, valid UTF-8 text goes into JSON */
static cJSON *safe_str(const char *s, size_t max)
{
    char buf[128];
    size_t o = 0;
    for (size_t i = 0; i < max && s[i] && o < sizeof(buf) - 1;) {
        unsigned char c = (unsigned char)s[i];
        size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool ok = len && i + len <= max && o + len < sizeof(buf) && (len > 1 || c >= 0x20);
        for (size_t k = 1; ok && k < len; k++) ok = ((unsigned char)s[i + k] & 0xC0) == 0x80;
        if (ok) {
            memcpy(buf + o, s + i, len);
            o += len;
            i += len;
        } else {
            i++;   /* drop the bad byte */
        }
    }
    buf[o] = 0;
    return cJSON_CreateString(buf);
}

cJSON *health_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "task_wdt_s", TWDT_MS / 1000);
    cJSON_AddBoolToObject(o, "ulp_wdt", s_ulp);
#if CONFIG_ULP_COPROC_ENABLED
    cJSON_AddNumberToObject(o, "ulp_resets", ulp_link_wdt_resets());
#endif
    if (s_rtc.has_last) {
        cJSON *h = cJSON_AddObjectToObject(o, "last_hang");
        cJSON_AddItemToObject(h, "reason", safe_str(s_rtc.last.reason, sizeof(s_rtc.last.reason)));
        cJSON_AddNumberToObject(h, "uptime_s", s_rtc.last.uptime_s);
        cJSON_AddNumberToObject(h, "count", s_rtc.last.count);
        cJSON_AddItemToObject(h, "state", safe_str(s_rtc.last.state, sizeof(s_rtc.last.state)));
        cJSON *l = cJSON_AddArrayToObject(h, "log");
        for (int i = 0; i < LOG_N; i++) {
            if (s_rtc.last.log[i][0]) cJSON_AddItemToArray(l, safe_str(s_rtc.last.log[i], LOG_W));
        }
    }
    return o;
}
