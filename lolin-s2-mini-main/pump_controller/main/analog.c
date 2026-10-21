/*
 * Analog input for the low-level condition, on any ADC pin chosen in the app.
 * ADC1 (GPIO1..10) is best; ADC2 (GPIO11..18) is shared with Wi-Fi: a read can
 * fail while Wi-Fi is busy, then the last value is kept.
 */
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "driver/rtc_io.h"
#include "analog.h"

#define SAMPLES 16

static const char *TAG = "analog";
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static adc_channel_t s_ch;
static volatile int s_raw = -1, s_mv = -1;

/* ADC calibration: ESP32-S2 has line fitting, ESP32-S3 curve fitting */
static esp_err_t cali_create(adc_unit_t unit, adc_channel_t ch, adc_cali_handle_t *out)
{
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t c = {.unit_id = unit, .chan = ch, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    return adc_cali_create_scheme_curve_fitting(&c, out);
#else
    (void)ch;
    adc_cali_line_fitting_config_t c = {.unit_id = unit, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    return adc_cali_create_scheme_line_fitting(&c, out);
#endif
}

static void cali_delete(adc_cali_handle_t h)
{
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_delete_scheme_curve_fitting(h);
#else
    adc_cali_delete_scheme_line_fitting(h);
#endif
}

void analog_init(int gpio)
{
    if (s_adc) {
        adc_oneshot_del_unit(s_adc);
        s_adc = NULL;
    }
    if (s_cali) {
        cali_delete(s_cali);
        s_cali = NULL;
    }
    s_raw = s_mv = -1;
    if (gpio <= 0) return;

    adc_unit_t unit;
    if (adc_oneshot_io_to_channel(gpio, &unit, &s_ch) != ESP_OK) {
        ESP_LOGE(TAG, "GPIO%d is not an ADC pin", gpio);
        return;
    }
    rtc_gpio_pullup_dis(gpio);
    rtc_gpio_pulldown_dis(gpio);

    adc_oneshot_unit_init_cfg_t ucfg = {.unit_id = unit};
    if (adc_oneshot_new_unit(&ucfg, &s_adc) != ESP_OK) {
        ESP_LOGE(TAG, "ADC unit init failed");
        s_adc = NULL;
        return;
    }
    adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    adc_oneshot_config_channel(s_adc, s_ch, &ccfg);
    if (cali_create(unit, s_ch, &s_cali) != ESP_OK) s_cali = NULL;
    ESP_LOGI(TAG, "voltage input on GPIO%d (ADC1 channel %d)", gpio, s_ch);
}

void analog_poll(void)
{
    if (!s_adc) return;
    int sum = 0, n = 0;
    for (int i = 0; i < SAMPLES; i++) {
        int v;
        if (adc_oneshot_read(s_adc, s_ch, &v) == ESP_OK) {
            sum += v;
            n++;
        }
    }
    if (!n) return;
    int raw = sum / n, mv = -1;
    if (s_cali) adc_cali_raw_to_voltage(s_cali, raw, &mv);
    s_raw = raw;
    s_mv = mv;
}

bool analog_get(int *raw, int *mv)
{
    *raw = s_raw;
    *mv = s_mv;
    return s_raw >= 0;
}
