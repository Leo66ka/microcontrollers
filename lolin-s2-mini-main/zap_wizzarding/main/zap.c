#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "soc/rtc_cntl_reg.h"
#include "analog.h"
#include "clock.h"
#include "settings.h"
#include "zap.h"
#include "inverter.h"
#include "display.h"

static const char *TAG = "zap";

#define TICK_MS   100
#define RTC_MAGIC 0x5A415031u   /* "ZAP1" */

/* Runtime state that survives a software reset / OTA (RTC slow memory) */
typedef struct {
    uint32_t magic;
    uint8_t  manual[ZAP_MAX_CH];     /* manual on/off */
    uint8_t  override[ZAP_MAX_CH];   /* manual set while a schedule is on */
    uint8_t  sched_prev[ZAP_MAX_CH]; /* last schedule state (to detect its edges) */
    uint8_t  out[ZAP_MAX_CH];        /* level last written (effective on) */
    uint32_t timer_left_ms[ZAP_MAX_CH];
    int32_t  shed;                   /* 0 none, 1 low, 2 high */
} zap_rtc_t;

static RTC_NOINIT_ATTR zap_rtc_t s_rtc;
static SemaphoreHandle_t s_lock;
static volatile int s_mv = -1;
static bool s_req[ZAP_MAX_CH], s_shed_ch[ZAP_MAX_CH];
static const char *s_src[ZAP_MAX_CH];
static uint32_t s_below_low_ms, s_below_high_ms;
static int s_adc_pin_used = -1;

static const uint8_t ALLOWED[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21,
                                  33, 34, 35, 36, 37, 38, 39, 40};
static int s_ch_pin[ZAP_MAX_CH];     /* pin each channel drives now, -1 = none */
static int s_btn_pin[ZAP_MAX_BTN];   /* pin each button reads now, -1 = none */
static uint8_t s_btn_stable[ZAP_MAX_BTN], s_btn_cnt[ZAP_MAX_BTN];
static uint32_t s_btn_presses[ZAP_MAX_BTN];

const char *zap_prio_str(int p)
{
    return p == PRIO_ABSOLUTE ? "absolute" : p == PRIO_HIGH ? "high" : "low";
}

bool zap_output_pin_ok(int pin)
{
    for (size_t i = 0; i < sizeof(ALLOWED); i++) {
        if (ALLOWED[i] == pin) return true;
    }
    return false;
}

bool zap_pin_allowed(int pin, int except_ch)
{
    if (!zap_output_pin_ok(pin)) return false;
    const settings_t *s = settings_get();
    if ((int)s->power.adc_pin == pin && s->power.volt_src == 0) return false;
    if (inverter_uses_pin(pin)) return false;
    if (s->oled.enabled && (pin == (int)s->oled.sda || pin == (int)s->oled.scl)) return false;
    for (int i = 0; i < ZAP_MAX_BTN; i++) {
        if (s->btn[i].used && s->btn[i].pin == pin) return false;
    }
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        if (i != except_ch && s->ch[i].used && s->ch[i].pin == pin) return false;
    }
    return true;
}

static void free_pin(int pin)
{
    if (pin < 0) return;
    gpio_hold_dis(pin);
    gpio_reset_pin(pin);   /* input, no pulls */
}

/* ------------------------------------------------------------------ outputs */

static void write_pin(int ch, bool on)
{
    const zap_ch_cfg_t *c = &settings_get()->ch[ch];
    int level = (on ? 1 : 0) ^ (c->active_low ? 1 : 0);
    gpio_hold_dis(c->pin);
    gpio_set_level(c->pin, level);
    gpio_hold_en(c->pin);   /* keeps the level through a reboot / update */
}

static void setup_pin(int ch, bool on)
{
    const zap_ch_cfg_t *c = &settings_get()->ch[ch];
    int level = (on ? 1 : 0) ^ (c->active_low ? 1 : 0);
    gpio_set_level(c->pin, level);   /* register first: the pad is still held */
    /* a previous program (e.g. pump_controller's ULP) may have routed this pin to the
     * RTC domain: take it back to the digital GPIO matrix */
    if (rtc_gpio_is_valid_gpio(c->pin)) rtc_gpio_deinit(c->pin);
    gpio_config_t io = {.pin_bit_mask = 1ULL << c->pin, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&io);
    gpio_set_level(c->pin, level);
    gpio_hold_en(c->pin);
    s_ch_pin[ch] = c->pin;
}

/* ------------------------------------------------------------------ buttons */

const char *zap_btn_action_str(int a)
{
    static const char *n[BTN_ACTIONS] = {"toggle", "on", "off", "timer", "all_off", "screen"};
    return a >= 0 && a < BTN_ACTIONS ? n[a] : "toggle";
}

int zap_btn_action_parse(const char *s)
{
    for (int a = 0; a < BTN_ACTIONS; a++) {
        if (!strcmp(s, zap_btn_action_str(a))) return a;
    }
    return -1;
}

/* (re)configure button inputs; pins no longer used are released */
static void setup_buttons(void)
{
    const settings_t *s = settings_get();
    for (int i = 0; i < ZAP_MAX_BTN; i++) {
        const zap_btn_cfg_t *b = &s->btn[i];
        int want = b->used ? b->pin : -1;
        bool still_used = false;   /* the old pin may now belong to a channel */
        for (int k = 0; k < ZAP_MAX_CH; k++) still_used |= s->ch[k].used && s->ch[k].pin == s_btn_pin[i];
        if (s_btn_pin[i] >= 0 && s_btn_pin[i] != want && !still_used) free_pin(s_btn_pin[i]);
        s_btn_pin[i] = want;
        if (want < 0) continue;
        if (rtc_gpio_is_valid_gpio(want)) rtc_gpio_deinit(want);
        gpio_hold_dis(want);
        gpio_config_t io = {.pin_bit_mask = 1ULL << want, .mode = GPIO_MODE_INPUT,
                            .pull_up_en = b->pull == 1, .pull_down_en = b->pull == 2};
        gpio_config(&io);
        s_btn_stable[i] = 0;
        s_btn_cnt[i] = 0;
    }
}

static bool btn_raw(int i)
{
    const zap_btn_cfg_t *b = &settings_get()->btn[i];
    return gpio_get_level(b->pin) == (b->active_high ? 1 : 0);
}

static void button_action(int i)
{
    const settings_t *s = settings_get();
    const zap_btn_cfg_t *b = &s->btn[i];
    int ch = b->target;
    bool ch_ok = ch < ZAP_MAX_CH && s->ch[ch].used;
    ESP_LOGI(TAG, "button %d (GPIO%d): %s ch%d", i + 1, b->pin, zap_btn_action_str(b->action), ch);
    display_wake();
    switch (b->action) {
    case BTN_TOGGLE: if (ch_ok) zap_switch(ch, !s_req[ch]); break;
    case BTN_ON:     if (ch_ok) zap_switch(ch, true); break;
    case BTN_OFF:    if (ch_ok) zap_switch(ch, false); break;
    case BTN_TIMER:
        if (ch_ok) zap_timer(ch, s_rtc.timer_left_ms[ch] ? 0 : (uint32_t)(b->minutes ? b->minutes : 1) * 60);
        break;
    case BTN_ALL_OFF:
        for (int k = 0; k < ZAP_MAX_CH; k++) {
            if (s->ch[k].used) zap_switch(k, false);
        }
        break;
    default: break;   /* BTN_SCREEN: the wake above is all */
    }
}

/* every tick: 2 equal samples in a row (100-200 ms) change the state */
static void poll_buttons(void)
{
    const settings_t *s = settings_get();
    for (int i = 0; i < ZAP_MAX_BTN; i++) {
        if (!s->btn[i].used || s_btn_pin[i] < 0) continue;
        uint8_t r = btn_raw(i);
        if (r == s_btn_stable[i]) { s_btn_cnt[i] = 0; continue; }
        if (++s_btn_cnt[i] < 2) continue;
        s_btn_cnt[i] = 0;
        s_btn_stable[i] = r;
        if (r) {
            s_btn_presses[i]++;
            button_action(i);
        }
    }
}

void zap_buttons_json(cJSON *arr)
{
    const settings_t *s = settings_get();
    for (int i = 0; i < ZAP_MAX_BTN; i++) {
        const zap_btn_cfg_t *b = &s->btn[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "n", i);
        cJSON_AddBoolToObject(o, "used", b->used);
        cJSON_AddNumberToObject(o, "pin", b->pin);
        cJSON_AddBoolToObject(o, "active_high", b->active_high);
        cJSON_AddStringToObject(o, "pull", b->pull == 1 ? "up" : b->pull == 2 ? "down" : "none");
        cJSON_AddStringToObject(o, "action", zap_btn_action_str(b->action));
        cJSON_AddNumberToObject(o, "target", b->target);
        cJSON_AddNumberToObject(o, "minutes", b->minutes);
        cJSON_AddBoolToObject(o, "pressed", b->used && s_btn_stable[i]);
        cJSON_AddNumberToObject(o, "presses", s_btn_presses[i]);
        cJSON_AddItemToArray(arr, o);
    }
}

static void save_manual(void)
{
    nvs_handle_t h;
    if (nvs_open("tor", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "zapst", s_rtc.manual, sizeof(s_rtc.manual));
    nvs_commit(h);
    nvs_close(h);
}

/* Stops a ULP coprocessor left running by a previous program (pump_controller):
 * it would keep driving its pins, and this program's RTC memory overlaps its code. */
static void stop_foreign_ulp(void)
{
    CLEAR_PERI_REG_MASK(RTC_CNTL_ULP_CP_TIMER_REG, RTC_CNTL_ULP_CP_SLP_TIMER_EN);
    SET_PERI_REG_MASK(RTC_CNTL_COCPU_CTRL_REG, RTC_CNTL_COCPU_DONE);
    SET_PERI_REG_MASK(RTC_CNTL_COCPU_CTRL_REG, RTC_CNTL_COCPU_SHUT_RESET_EN);
}

void zap_init(void)
{
    stop_foreign_ulp();
    s_lock = xSemaphoreCreateMutex();
    for (int i = 0; i < ZAP_MAX_CH; i++) s_ch_pin[i] = -1;
    for (int i = 0; i < ZAP_MAX_BTN; i++) s_btn_pin[i] = -1;
    if (s_rtc.magic != RTC_MAGIC) {
        /* cold boot: manual states from NVS, no timers */
        memset(&s_rtc, 0, sizeof(s_rtc));
        s_rtc.magic = RTC_MAGIC;
        nvs_handle_t h;
        if (nvs_open("tor", NVS_READONLY, &h) == ESP_OK) {
            size_t len = sizeof(s_rtc.manual);
            nvs_get_blob(h, "zapst", s_rtc.manual, &len);
            nvs_close(h);
        }
        for (int i = 0; i < ZAP_MAX_CH; i++) s_rtc.out[i] = 0;
        ESP_LOGI(TAG, "cold start: outputs off, manual states restored from flash");
    } else {
        ESP_LOGW(TAG, "warm restart: outputs kept as they were");
    }
    const settings_t *s = settings_get();
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        if (s->ch[i].used && zap_pin_allowed(s->ch[i].pin, i)) setup_pin(i, s_rtc.out[i]);
    }
    setup_buttons();
}

/* ------------------------------------------------------------------ logic */

static bool in_window(uint16_t on, uint16_t off, int now)
{
    if (on == off) return false;
    return on < off ? (now >= on && now < off) : (now >= on || now < off);   /* across midnight */
}

static void update_voltage(void)
{
    const zap_power_cfg_t *p = &settings_get()->power;
    if (p->volt_src == 1) {   /* battery voltage reported by the inverter */
        s_mv = inverter_battery_mv();
        return;
    }
    if ((int)p->adc_pin != s_adc_pin_used) {
        s_adc_pin_used = p->adc_pin;
        analog_init(p->adc_pin);
    }
    if (!p->adc_pin) { s_mv = -1; return; }
    analog_poll();
    int raw, mv;
    if (analog_get(&raw, &mv) && mv >= 0) {
        s_mv = (int)((int64_t)mv * p->divider_x1000 / 1000);
    }
}

static void update_shed(uint32_t dt)
{
    const zap_power_cfg_t *p = &settings_get()->power;
    int v = s_mv;
    int shed = s_rtc.shed;
    if (!p->low_mv && !p->high_mv) {
        shed = 0;
    } else if (v < 0) {
        /* no voltage right now (sensor / inverter data lost): keep the current state */
    } else {
        s_below_low_ms = (p->low_mv && v < (int)p->low_mv) ? s_below_low_ms + dt : 0;
        s_below_high_ms = (p->high_mv && v < (int)p->high_mv) ? s_below_high_ms + dt : 0;
        if (s_below_high_ms >= p->delay_ms && p->high_mv) shed = 2;
        else if (s_below_low_ms >= p->delay_ms && p->low_mv && shed < 1) shed = 1;
        /* return with hysteresis, one level at a time */
        if (shed == 2 && (!p->high_mv || v > (int)(p->high_mv + p->hyst_mv))) shed = p->low_mv && v < (int)(p->low_mv + p->hyst_mv) ? 1 : 0;
        if (shed == 1 && (!p->low_mv || v > (int)(p->low_mv + p->hyst_mv))) shed = 0;
    }
    if (shed != s_rtc.shed) {
        ESP_LOGW(TAG, "power %d mV: %s", v, shed == 2 ? "shedding LOW and HIGH priority" : shed == 1 ? "shedding LOW priority" : "all loads allowed");
        s_rtc.shed = shed;
    }
}

static void step(uint32_t dt)
{
    const settings_t *s = settings_get();
    int now_min = -1;
    if (clock_valid()) {
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        now_min = tm.tm_hour * 60 + tm.tm_min;
    }
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        const zap_ch_cfg_t *c = &s->ch[i];
        if (!c->used) { s_req[i] = false; s_src[i] = "none"; continue; }

        if (s_rtc.timer_left_ms[i]) {
            s_rtc.timer_left_ms[i] = s_rtc.timer_left_ms[i] > dt ? s_rtc.timer_left_ms[i] - dt : 0;
            if (!s_rtc.timer_left_ms[i]) ESP_LOGI(TAG, "ch%d '%s': timer done", i, c->name);
        }
        bool sched_active = c->sched_on && now_min >= 0;
        bool sched = sched_active && in_window(c->on_min, c->off_min, now_min);
        if (sched_active && sched != (bool)s_rtc.sched_prev[i]) {
            s_rtc.override[i] = 0;   /* schedule edge ends a manual override */
            s_rtc.sched_prev[i] = sched;
        }

        if (s_rtc.timer_left_ms[i]) { s_req[i] = true; s_src[i] = "timer"; }
        else if (sched_active && !s_rtc.override[i]) { s_req[i] = sched; s_src[i] = "schedule"; }
        else { s_req[i] = s_rtc.manual[i]; s_src[i] = sched_active ? "override" : "manual"; }

        s_shed_ch[i] = s_req[i] && ((c->priority == PRIO_LOW && s_rtc.shed >= 1) ||
                                    (c->priority == PRIO_HIGH && s_rtc.shed >= 2));
        bool on = s_req[i] && !s_shed_ch[i];
        if (on != (bool)s_rtc.out[i]) {
            ESP_LOGI(TAG, "ch%d '%s' (GPIO%d) -> %s (%s%s)", i, c->name, c->pin, on ? "ON" : "off", s_src[i],
                     s_shed_ch[i] ? ", shed" : "");
            s_rtc.out[i] = on;
            write_pin(i, on);
        }
    }
}

static void zap_task(void *arg)
{
    uint32_t n = 0;
    while (1) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (n % 5 == 0) update_voltage();      /* every 500 ms */
        update_shed(TICK_MS);
        step(TICK_MS);
        xSemaphoreGive(s_lock);
        poll_buttons();   /* outside the lock: actions call zap_switch / zap_timer */
        n++;
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}

void zap_start(void)
{
    xTaskCreate(zap_task, "zap", 4096, NULL, 6, NULL);
}

/* ------------------------------------------------------------------ commands */

esp_err_t zap_switch(int ch, bool on)
{
    if (ch < 0 || ch >= ZAP_MAX_CH || !settings_get()->ch[ch].used) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_rtc.manual[ch] = on;
    s_rtc.timer_left_ms[ch] = 0;
    if (settings_get()->ch[ch].sched_on) s_rtc.override[ch] = 1;
    step(0);
    xSemaphoreGive(s_lock);
    save_manual();
    return ESP_OK;
}

esp_err_t zap_timer(int ch, uint32_t seconds)
{
    if (ch < 0 || ch >= ZAP_MAX_CH || !settings_get()->ch[ch].used) return ESP_ERR_INVALID_ARG;
    if (seconds > 7 * 24 * 3600) seconds = 7 * 24 * 3600;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_rtc.timer_left_ms[ch] = seconds * 1000;
    if (seconds) {
        s_rtc.manual[ch] = 0;   /* "on for N, then off": off when the timer ends */
        if (settings_get()->ch[ch].sched_on) s_rtc.override[ch] = 1;
    }
    step(0);
    xSemaphoreGive(s_lock);
    if (seconds) save_manual();
    return ESP_OK;
}

void zap_config_changed(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const settings_t *s = settings_get();
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        int want = s->ch[i].used ? s->ch[i].pin : -1;
        if (s_ch_pin[i] >= 0 && s_ch_pin[i] != want) {   /* moved / deleted: release the old pin */
            bool reused = false;
            for (int k = 0; k < ZAP_MAX_CH; k++) reused |= k != i && s->ch[k].used && s->ch[k].pin == s_ch_pin[i];
            if (!reused) free_pin(s_ch_pin[i]);
            s_ch_pin[i] = -1;
        }
        if (s->ch[i].used) setup_pin(i, s_rtc.out[i]);   /* new pin / level */
        else { s_rtc.out[i] = 0; s_rtc.manual[i] = 0; s_rtc.timer_left_ms[i] = 0; }
    }
    setup_buttons();
    s_below_low_ms = s_below_high_ms = 0;
    step(0);
    xSemaphoreGive(s_lock);
    save_manual();
}

void zap_release_outputs(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const settings_t *s = settings_get();
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        if (!s->ch[i].used) continue;
        write_pin(i, false);
        gpio_hold_dis(s->ch[i].pin);
        s_rtc.out[i] = 0;
    }
    s_rtc.magic = 0;   /* next boot is a cold start: nothing to restore */
    /* keep the lock: the chip reboots right after this */
}

/* ------------------------------------------------------------------ JSON */

static void hhmm(char *out, uint16_t m)
{
    snprintf(out, 6, "%02u:%02u", (unsigned)(m / 60) % 24, (unsigned)(m % 60));
}

static cJSON *channel_cfg_json(int i)
{
    const zap_ch_cfg_t *c = &settings_get()->ch[i];
    char a[6], b[6];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "id", i);
    cJSON_AddStringToObject(o, "name", c->name);
    cJSON_AddNumberToObject(o, "pin", c->pin);
    cJSON_AddBoolToObject(o, "active_low", c->active_low);
    cJSON_AddStringToObject(o, "priority", zap_prio_str(c->priority));
    cJSON *sc = cJSON_AddObjectToObject(o, "schedule");
    cJSON_AddBoolToObject(sc, "enabled", c->sched_on);
    hhmm(a, c->on_min);
    hhmm(b, c->off_min);
    cJSON_AddStringToObject(sc, "on", a);
    cJSON_AddStringToObject(sc, "off", b);
    return o;
}

static cJSON *power_json(void)
{
    const zap_power_cfg_t *p = &settings_get()->power;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "adc_pin", p->adc_pin);
    cJSON_AddNumberToObject(o, "divider", p->divider_x1000 / 1000.0);
    cJSON_AddNumberToObject(o, "low_mv", p->low_mv);
    cJSON_AddNumberToObject(o, "high_mv", p->high_mv);
    cJSON_AddNumberToObject(o, "hyst_mv", p->hyst_mv);
    cJSON_AddNumberToObject(o, "delay_ms", p->delay_ms);
    cJSON_AddStringToObject(o, "volt_src", p->volt_src == 1 ? "inverter" : "adc");
    return o;
}

cJSON *zap_status_json(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const settings_t *s = settings_get();
    cJSON *o = cJSON_CreateObject();
    cJSON *pw = cJSON_AddObjectToObject(o, "power");
    cJSON_AddNumberToObject(pw, "mv", s_mv);
    cJSON_AddStringToObject(pw, "shed", s_rtc.shed == 2 ? "high" : s_rtc.shed == 1 ? "low" : "none");
    cJSON_AddNumberToObject(pw, "adc_pin", s->power.adc_pin);
    cJSON_AddStringToObject(pw, "volt_src", s->power.volt_src == 1 ? "inverter" : "adc");
    cJSON *btns = cJSON_AddArrayToObject(o, "buttons");
    for (int i = 0; i < ZAP_MAX_BTN; i++) {
        if (!s->btn[i].used) continue;
        cJSON *b = cJSON_CreateObject();
        cJSON_AddNumberToObject(b, "n", i);
        cJSON_AddNumberToObject(b, "pin", s->btn[i].pin);
        cJSON_AddBoolToObject(b, "pressed", s_btn_stable[i]);
        cJSON_AddNumberToObject(b, "presses", s_btn_presses[i]);
        cJSON_AddItemToArray(btns, b);
    }
    cJSON *arr = cJSON_AddArrayToObject(o, "channels");
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        if (!s->ch[i].used) continue;
        cJSON *c = channel_cfg_json(i);
        cJSON_AddBoolToObject(c, "on", s_rtc.out[i]);
        cJSON_AddBoolToObject(c, "requested", s_req[i]);
        cJSON_AddBoolToObject(c, "manual", s_rtc.manual[i]);
        cJSON_AddStringToObject(c, "source", s_src[i] ? s_src[i] : "manual");
        cJSON_AddNumberToObject(c, "timer_left_ms", s_rtc.timer_left_ms[i]);
        cJSON_AddBoolToObject(c, "shed", s_shed_ch[i]);
        cJSON_AddItemToArray(arr, c);
    }
    xSemaphoreGive(s_lock);
    return o;
}

cJSON *zap_config_json(void)
{
    const settings_t *s = settings_get();
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "channels");
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        if (s->ch[i].used) cJSON_AddItemToArray(arr, channel_cfg_json(i));
    }
    cJSON_AddItemToObject(o, "power", power_json());
    cJSON_AddItemToObject(o, "inverter", inverter_config_json());
    cJSON *pins = cJSON_AddArrayToObject(o, "allowed_pins");
    for (size_t i = 0; i < sizeof(ALLOWED); i++) cJSON_AddItemToArray(pins, cJSON_CreateNumber(ALLOWED[i]));
    cJSON *adc = cJSON_AddArrayToObject(o, "adc_pins");
    for (int p = 1; p <= 10; p++) cJSON_AddItemToArray(adc, cJSON_CreateNumber(p));
    cJSON_AddNumberToObject(o, "max_channels", ZAP_MAX_CH);
    return o;
}

void zap_brief(zap_brief_t *b)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    b->mv = s_mv;
    b->shed = s_rtc.shed;
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        b->on[i] = s_rtc.out[i];
        b->shed_ch[i] = s_shed_ch[i];
    }
    xSemaphoreGive(s_lock);
}
