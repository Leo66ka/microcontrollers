#include <math.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "soc/soc_caps.h"
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
#include "driver/rtc_io.h"
#endif
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_attr.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "soc/soc_caps.h"
#include "io.h"

static const char *TAG = "io";

typedef struct {
    /* in */
    bool raw, stable;
    uint16_t stable_ms;
    /* out / pwm / rgb */
    bool on;
    float duty;
    uint32_t rgb;
    int8_t ledc[3];          /* LEDC channels, -1 none */
    /* adc */
    adc_unit_t unit;
    adc_channel_t ch;
    adc_cali_handle_t cali;
    int mv;                  /* -1 = no reading yet */
    float value;
    /* ws2812 */
    led_strip_handle_t strip;
} pin_rt_t;

static SemaphoreHandle_t s_lock;

/* Outputs keep their level through a reboot / update: last logical level per GPIO
 * in RTC memory, and the pad is held (gpio_hold) so it never glitches. */
#define OUT_MAGIC 0x524F5554u   /* "ROUT" */
static RTC_NOINIT_ATTR uint32_t s_out_magic;
static RTC_NOINIT_ATTR uint64_t s_out_level;
static bool s_warm;
static const cfg_t *s_cfg;
static pin_rt_t s_rt[CFG_MAX_PINS];
static adc_oneshot_unit_handle_t s_adc[2];
static uint32_t s_adc_ms;

/* LEDC timers: one per frequency + resolution (4 timers); pins use 10 bit duty */
static uint32_t s_timer_freq[LEDC_TIMER_MAX];
static uint8_t s_timer_bits[LEDC_TIMER_MAX];
static bool s_timer_own[LEDC_TIMER_MAX];     /* a module changes its frequency */
static uint8_t s_ch_timer[LEDC_CHANNEL_MAX];
static uint8_t s_ledc_used;

void io_init(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    s_warm = s_out_magic == OUT_MAGIC && r != ESP_RST_POWERON && r != ESP_RST_BROWNOUT && r != ESP_RST_UNKNOWN;
    if (!s_warm) {
        s_out_magic = OUT_MAGIC;
        s_out_level = 0;
    }
    s_lock = xSemaphoreCreateMutex();
    for (int i = 0; i < CFG_MAX_PINS; i++) memset(s_rt[i].ledc, -1, sizeof(s_rt[i].ledc));
}

/* ------------------------------------------------------------------ release */

static void release(const pin_cfg_t *p, pin_rt_t *rt)
{
    for (int k = 0; k < 3; k++) {
        if (rt->ledc[k] >= 0) ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)rt->ledc[k], p->active_low ? 1 : 0);
        rt->ledc[k] = -1;
    }
    if (rt->strip) {
        led_strip_clear(rt->strip);
        led_strip_del(rt->strip);
        rt->strip = NULL;
    }
    if (rt->cali) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_delete_scheme_curve_fitting(rt->cali);
#else
        adc_cali_delete_scheme_line_fitting(rt->cali);
#endif
        rt->cali = NULL;
    }
    if (p->type == PIN_I2C) return;   /* the display task owns the bus */
    if (p->type == PIN_OUT) s_out_level &= ~(1ULL << p->gpio[0]);
    for (int k = 0; k < p->ngpio; k++) {
        gpio_hold_dis(p->gpio[k]);
        gpio_reset_pin(p->gpio[k]);
    }
}

/* ------------------------------------------------------------------ set up */

static int ledc_timer_for(uint32_t freq, int bits, bool own)
{
    for (int t = 0; !own && t < LEDC_TIMER_MAX; t++) {
        if (s_timer_freq[t] == freq && s_timer_bits[t] == bits && !s_timer_own[t]) return t;
    }
    for (int t = 0; t < LEDC_TIMER_MAX; t++) {
        if (!s_timer_freq[t]) {
            ledc_timer_config_t tc = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = (ledc_timer_bit_t)bits,
                                      .timer_num = (ledc_timer_t)t, .freq_hz = freq, .clk_cfg = LEDC_AUTO_CLK};
            if (ledc_timer_config(&tc) != ESP_OK) return -1;
            s_timer_freq[t] = freq;
            s_timer_bits[t] = (uint8_t)bits;
            s_timer_own[t] = own;
            return t;
        }
    }
    return -1;
}

static int ledc_attach_bits(int gpio, uint32_t freq, int bits, bool own, bool invert)
{
    if (s_ledc_used >= LEDC_CHANNEL_MAX) return -1;
    int t = ledc_timer_for(freq, bits, own);
    if (t < 0) {
        ESP_LOGW(TAG, "no free PWM timer for %u Hz", (unsigned)freq);
        return -1;
    }
    int ch = s_ledc_used++;
    ledc_channel_config_t cc = {.gpio_num = gpio, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = (ledc_channel_t)ch,
                                .timer_sel = (ledc_timer_t)t, .duty = 0, .hpoint = 0,
                                .flags.output_invert = invert};
    if (ledc_channel_config(&cc) != ESP_OK) return -1;
    s_ch_timer[ch] = (uint8_t)t;
    return ch;
}

static int ledc_attach(int gpio, uint32_t freq, bool invert)
{
    return ledc_attach_bits(gpio, freq, 10, false, invert);
}

/* ------------------------------------------------------------------ for modules */

int io_ledc_alloc(int gpio, uint32_t freq, int bits, bool own_timer)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int ch = ledc_attach_bits(gpio, freq, bits, own_timer, false);
    xSemaphoreGive(s_lock);
    return ch;
}

void io_ledc_write(int ch, uint32_t duty)
{
    if (ch < 0) return;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch);
}

bool io_ledc_freq(int ch, uint32_t freq)
{
    if (ch < 0 || !freq) return false;
    int t = s_ch_timer[ch];
    if (!s_timer_own[t]) return false;
    return ledc_set_freq(LEDC_LOW_SPEED_MODE, (ledc_timer_t)t, freq) == ESP_OK;
}

void io_ledc_free(int ch)
{
    if (ch >= 0) ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, 0);
}

adc_oneshot_unit_handle_t io_adc_unit(adc_unit_t u)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_adc[u]) {
        adc_oneshot_unit_init_cfg_t uc = {.unit_id = u};
        if (adc_oneshot_new_unit(&uc, &s_adc[u]) != ESP_OK) s_adc[u] = NULL;
    }
    xSemaphoreGive(s_lock);
    return s_adc[u];
}

static void ledc_duty(int ch, float d)
{
    if (ch < 0) return;
    if (d < 0) d = 0;
    if (d > 1) d = 1;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, (uint32_t)lroundf(d * 1023));
    ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch);
}

static void setup(const pin_cfg_t *p, pin_rt_t *rt)
{
    for (int k = 0; k < p->ngpio; k++) {
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
        if (rtc_gpio_is_valid_gpio(p->gpio[k])) rtc_gpio_deinit(p->gpio[k]);   /* e.g. left by a ULP program */
#endif
        gpio_hold_dis(p->gpio[k]);
    }
    rt->mv = -1;
    switch (p->type) {
    case PIN_IN: {
        gpio_config_t io = {.pin_bit_mask = 1ULL << p->gpio[0], .mode = GPIO_MODE_INPUT,
                            .pull_up_en = p->pull == 1, .pull_down_en = p->pull == 2};
        gpio_config(&io);
        rt->raw = rt->stable = (gpio_get_level(p->gpio[0]) == (p->active_low ? 0 : 1));
        break;
    }
    case PIN_OUT: {
        /* after a warm reboot: the level it had (a load stays on), else its initial level */
        bool on = s_warm ? (s_out_level >> p->gpio[0]) & 1 : p->init;
        int lvl = (on ? 1 : 0) ^ (p->active_low ? 1 : 0);
        gpio_set_level(p->gpio[0], lvl);   /* register first: the pad may still be held */
        gpio_config_t io = {.pin_bit_mask = 1ULL << p->gpio[0], .mode = GPIO_MODE_OUTPUT};
        gpio_config(&io);
        gpio_set_level(p->gpio[0], lvl);
        gpio_hold_en(p->gpio[0]);
        rt->on = on;
        if (on) s_out_level |= 1ULL << p->gpio[0];
        else s_out_level &= ~(1ULL << p->gpio[0]);
        break;
    }
    case PIN_PWM:
        rt->ledc[0] = (int8_t)ledc_attach(p->gpio[0], p->freq, p->active_low);
        ledc_duty(rt->ledc[0], 0);
        break;
    case PIN_RGB:
        for (int k = 0; k < 3; k++) {
            rt->ledc[k] = (int8_t)ledc_attach(p->gpio[k], 5000, p->active_low);
            ledc_duty(rt->ledc[k], 0);
        }
        break;
    case PIN_ADC: {
        if (adc_oneshot_io_to_channel(p->gpio[0], &rt->unit, &rt->ch) != ESP_OK) break;
        if (!s_adc[rt->unit]) {
            adc_oneshot_unit_init_cfg_t uc = {.unit_id = rt->unit};
            if (adc_oneshot_new_unit(&uc, &s_adc[rt->unit]) != ESP_OK) break;
        }
        adc_oneshot_chan_cfg_t cc = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        adc_oneshot_config_channel(s_adc[rt->unit], rt->ch, &cc);
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_curve_fitting_config_t cal = {.unit_id = rt->unit, .chan = rt->ch, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        if (adc_cali_create_scheme_curve_fitting(&cal, &rt->cali) != ESP_OK) rt->cali = NULL;
#else
        adc_cali_line_fitting_config_t cal = {.unit_id = rt->unit, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        if (adc_cali_create_scheme_line_fitting(&cal, &rt->cali) != ESP_OK) rt->cali = NULL;
#endif
        break;
    }
    case PIN_WS2812: {
        led_strip_config_t sc = {
            .strip_gpio_num = p->gpio[0],
            .max_leds = p->count,
            .led_model = LED_MODEL_WS2812,
            .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_RGB,   /* fx.c orders the bytes */
        };
        led_strip_rmt_config_t rc = {.clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 10 * 1000 * 1000,
                                     .mem_block_symbols = 64};
        if (led_strip_new_rmt_device(&sc, &rc, &rt->strip) != ESP_OK) {
            ESP_LOGE(TAG, "LED strip on GPIO%d failed", p->gpio[0]);
            rt->strip = NULL;
        } else {
            led_strip_clear(rt->strip);
        }
        break;
    }
    default:
        break;   /* i2c: display.c, uart: modules */
    }
}

void io_apply(const cfg_t *old, const cfg_t *nw)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (old) {
        for (int i = 0; i < old->npins; i++) release(&old->pins[i], &s_rt[i]);
    }
    for (int i = 0; i < 2; i++) {
        if (s_adc[i]) { adc_oneshot_del_unit(s_adc[i]); s_adc[i] = NULL; }
    }
    memset(s_timer_freq, 0, sizeof(s_timer_freq));
    memset(s_timer_own, 0, sizeof(s_timer_own));
    s_ledc_used = 0;
    memset(s_rt, 0, sizeof(s_rt));
    for (int i = 0; i < CFG_MAX_PINS; i++) memset(s_rt[i].ledc, -1, sizeof(s_rt[i].ledc));
    s_cfg = nw;
    for (int i = 0; i < nw->npins; i++) setup(&nw->pins[i], &s_rt[i]);
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------ poll */

void io_poll(uint32_t dt)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const cfg_t *c = s_cfg;
    bool sample = (s_adc_ms += dt) >= 100;
    if (sample) s_adc_ms = 0;
    for (int i = 0; c && i < c->npins; i++) {
        const pin_cfg_t *p = &c->pins[i];
        pin_rt_t *rt = &s_rt[i];
        if (p->type == PIN_IN) {
            bool r = gpio_get_level(p->gpio[0]) == (p->active_low ? 0 : 1);
            if (r != rt->raw) { rt->raw = r; rt->stable_ms = 0; }
            else if (r != rt->stable && (rt->stable_ms += dt) >= p->debounce_ms) rt->stable = r;
        } else if (p->type == PIN_ADC && sample && s_adc[rt->unit]) {
            int sum = 0, n = 0;
            for (int k = 0; k < 8; k++) {
                int v;
                if (adc_oneshot_read(s_adc[rt->unit], rt->ch, &v) == ESP_OK) { sum += v; n++; }
            }
            if (!n) continue;   /* ADC2 busy with Wi-Fi: keep the last value */
            int raw = sum / n, mv = raw;
            if (rt->cali) adc_cali_raw_to_voltage(rt->cali, raw, &mv);
            else mv = raw * 2500 / ((1 << SOC_ADC_RTC_MAX_BITWIDTH) - 1);
            /* light smoothing so the shown value does not jump */
            rt->mv = rt->mv < 0 ? mv : (rt->mv * 3 + mv) / 4;
            rt->value = rt->mv / 1000.0f * p->mul + p->offset;
        }
    }
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------ access */

static bool ok_pin(int pin, pin_type_t t)
{
    return s_cfg && pin >= 0 && pin < s_cfg->npins && s_cfg->pins[pin].type == t;
}

bool io_in(int pin) { return ok_pin(pin, PIN_IN) && s_rt[pin].stable; }

bool io_adc(int pin, float *value, int *mv)
{
    if (!ok_pin(pin, PIN_ADC) || s_rt[pin].mv < 0) return false;
    if (value) *value = s_rt[pin].value;
    if (mv) *mv = s_rt[pin].mv;
    return true;
}

void io_out(int pin, bool on)
{
    if (!ok_pin(pin, PIN_OUT) || s_rt[pin].on == on) return;
    s_rt[pin].on = on;
    int g = s_cfg->pins[pin].gpio[0];
    if (on) s_out_level |= 1ULL << g;
    else s_out_level &= ~(1ULL << g);
    gpio_hold_dis(g);
    gpio_set_level(g, (on ? 1 : 0) ^ (s_cfg->pins[pin].active_low ? 1 : 0));
    gpio_hold_en(g);
}

void io_pwm(int pin, float duty)
{
    if (!ok_pin(pin, PIN_PWM) || fabsf(s_rt[pin].duty - duty) < 0.001f) return;
    s_rt[pin].duty = duty;
    ledc_duty(s_rt[pin].ledc[0], duty);
}

void io_rgb(int pin, uint32_t rgb)
{
    if (!ok_pin(pin, PIN_RGB) || s_rt[pin].rgb == rgb) return;
    s_rt[pin].rgb = rgb;
    for (int k = 0; k < 3; k++) ledc_duty(s_rt[pin].ledc[k], ((rgb >> (16 - 8 * k)) & 0xFF) / 255.0f);
}

led_strip_handle_t io_strip(int pin) { return ok_pin(pin, PIN_WS2812) ? s_rt[pin].strip : NULL; }

cJSON *io_state_json(void)
{
    cJSON *a = cJSON_CreateArray();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const cfg_t *c = s_cfg;
    for (int i = 0; c && i < c->npins; i++) {
        const pin_cfg_t *p = &c->pins[i];
        pin_rt_t *rt = &s_rt[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "gpio", p->gpio[0]);
        cJSON_AddStringToObject(o, "type", pin_type_str(p->type));
        switch (p->type) {
        case PIN_IN: cJSON_AddBoolToObject(o, "on", rt->stable); break;
        case PIN_OUT: cJSON_AddBoolToObject(o, "on", rt->on); break;
        case PIN_PWM: cJSON_AddNumberToObject(o, "duty", round((double)rt->duty * 1000) / 1000); break;
        case PIN_RGB: {
            char b[8];
            snprintf(b, sizeof(b), "#%06lx", (unsigned long)rt->rgb);
            cJSON_AddStringToObject(o, "color", b);
            break;
        }
        case PIN_ADC:
            if (rt->mv >= 0) {
                cJSON_AddNumberToObject(o, "mv", rt->mv);
                cJSON_AddNumberToObject(o, "value", round((double)rt->value * 1000) / 1000);
            }
            break;
        case PIN_WS2812: cJSON_AddBoolToObject(o, "ready", rt->strip != NULL); break;
        default: break;
        }
        cJSON_AddItemToArray(a, o);
    }
    xSemaphoreGive(s_lock);
    return a;
}
