/*
 * Sensors: DS18B20 (1-Wire), DHT11/22, I2C climate sensors (BME280 / BMP280 /
 * AHT20 / SHT3x), HC-SR04 distance, AC/DC current (ACS712, SCT-013).
 * Everything runs in the signal task's 10 ms tick as small state machines:
 * nothing waits there for a conversion.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "hw.h"
#include "io.h"
#include "mod_drv.h"
#include "sig.h"

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* ================================================================== 1-Wire */

static void ow_low(int g) { gpio_set_level(g, 0); }
static void ow_release(int g) { gpio_set_level(g, 1); }   /* open drain: the pull-up takes it high */

static bool ow_reset(int g)
{
    ow_low(g);
    esp_rom_delay_us(480);
    taskENTER_CRITICAL(&s_mux);
    ow_release(g);
    esp_rom_delay_us(70);
    bool present = gpio_get_level(g) == 0;
    taskEXIT_CRITICAL(&s_mux);
    esp_rom_delay_us(410);
    return present;
}

static void ow_write_bit(int g, int b)
{
    taskENTER_CRITICAL(&s_mux);
    ow_low(g);
    esp_rom_delay_us(b ? 6 : 60);
    ow_release(g);
    esp_rom_delay_us(b ? 64 : 10);
    taskEXIT_CRITICAL(&s_mux);
}

static int ow_read_bit(int g)
{
    taskENTER_CRITICAL(&s_mux);
    ow_low(g);
    esp_rom_delay_us(6);
    ow_release(g);
    esp_rom_delay_us(9);
    int b = gpio_get_level(g);
    taskEXIT_CRITICAL(&s_mux);
    esp_rom_delay_us(55);
    return b;
}

static void ow_write(int g, uint8_t v)
{
    for (int i = 0; i < 8; i++) ow_write_bit(g, (v >> i) & 1);
}

static uint8_t ow_read(int g)
{
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint8_t)(ow_read_bit(g) << i);
    return v;
}

static uint8_t crc8(const uint8_t *d, int n)
{
    uint8_t c = 0;
    for (int i = 0; i < n; i++) {
        uint8_t b = d[i];
        for (int k = 0; k < 8; k++) {
            uint8_t mix = (c ^ b) & 1;
            c >>= 1;
            if (mix) c ^= 0x8C;
            b >>= 1;
        }
    }
    return c;
}

/* finds up to max ROM codes on the bus (Maxim search algorithm) */
static int ow_search(int g, uint8_t (*rom)[8], int max)
{
    int found = 0, last_disc = 0;
    uint8_t cur[8] = {0};
    bool done = false;
    while (!done && found < max) {
        if (!ow_reset(g)) break;
        ow_write(g, 0xF0);
        int disc = 0;
        for (int bit = 1; bit <= 64; bit++) {
            int a = ow_read_bit(g), b = ow_read_bit(g);
            if (a && b) return found;   /* nobody answers */
            int dir;
            if (a != b) dir = a;
            else {
                dir = bit < last_disc ? (cur[(bit - 1) / 8] >> ((bit - 1) % 8)) & 1 : bit == last_disc;
                if (!dir) disc = bit;
            }
            if (dir) cur[(bit - 1) / 8] |= (uint8_t)(1 << ((bit - 1) % 8));
            else cur[(bit - 1) / 8] &= (uint8_t)~(1 << ((bit - 1) % 8));
            ow_write_bit(g, dir);
        }
        if (crc8(cur, 7) == cur[7] && (cur[0] == 0x28 || cur[0] == 0x22 || cur[0] == 0x10)) memcpy(rom[found++], cur, 8);
        last_disc = disc;
        done = disc == 0;
    }
    return found;
}

/* ================================================================== DS18B20 */

typedef struct {
    int g, interval, phase_ms, n, errors;
    bool converting, ok;
    uint8_t rom[4][8];
    float t[4];
} ds_t;

static const drv_out_t DS_OUTS[] = {{"temp", 1}, {"t2", 1}, {"t3", 1}, {"t4", 1}, {"count", 1}, {"ok", 0}, {NULL, 0}};

static const char *ds_check(const cfg_t *c, const mod_cfg_t *m) { return drv_check_gpio(m, "pin", true, true, false, false); }
static int ds_gpios(const mod_cfg_t *m, int *o, int max) { return drv_add_gpio(o, 0, max, drv_gpio(m, "pin")); }

static void *ds_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    ds_t *s = drv_alloc(sizeof(ds_t));
    if (!s) DRV_ERR("no memory");
    s->g = drv_gpio(m, "pin");
    s->interval = (int)fmax(1000, drv_num(m, "interval_ms", 2000));
    gpio_config_t io = {.pin_bit_mask = 1ULL << s->g, .mode = GPIO_MODE_INPUT_OUTPUT_OD, .pull_up_en = 1};
    gpio_config(&io);
    ow_release(s->g);
    s->n = ow_search(s->g, s->rom, 4);
    s->phase_ms = s->interval;   /* first reading right away */
    return s;
}

static void ds_stop(void *st)
{
    ds_t *s = st;
    gpio_reset_pin(s->g);
    free(s);
}

static void ds_tick(void *st, uint32_t dt)
{
    ds_t *s = st;
    s->phase_ms += (int)dt;
    if (!s->converting) {
        if (s->phase_ms < s->interval) return;
        if (!s->n) s->n = ow_search(s->g, s->rom, 4);   /* plugged in later */
        if (!s->n || !ow_reset(s->g)) { s->ok = false; s->phase_ms = 0; return; }
        ow_write(s->g, 0xCC);   /* all sensors */
        ow_write(s->g, 0x44);   /* convert */
        s->converting = true;
        s->phase_ms = 0;
        return;
    }
    if (s->phase_ms < 800) return;
    s->converting = false;
    s->phase_ms = 0;
    bool any = false;
    for (int i = 0; i < s->n; i++) {
        if (!ow_reset(s->g)) break;
        ow_write(s->g, 0x55);
        for (int k = 0; k < 8; k++) ow_write(s->g, s->rom[i][k]);
        ow_write(s->g, 0xBE);
        uint8_t d[9];
        for (int k = 0; k < 9; k++) d[k] = ow_read(s->g);
        if (crc8(d, 8) != d[8]) { s->errors++; continue; }
        int16_t raw = (int16_t)(d[0] | d[1] << 8);
        s->t[i] = s->rom[i][0] == 0x10 ? raw / 2.0f : raw / 16.0f;   /* DS18S20: 0.5 °C */
        any = true;
    }
    s->ok = any;
    if (!any) s->n = 0;   /* search again next time */
}

static float ds_out(void *st, int i)
{
    ds_t *s = st;
    if (i < 4) return s->t[i];
    return i == 4 ? (float)s->n : s->ok;
}

static void ds_info(void *st, cJSON *o)
{
    ds_t *s = st;
    cJSON *a = cJSON_AddArrayToObject(o, "sensors");
    for (int i = 0; i < s->n; i++) {
        char id[17];
        for (int k = 0; k < 8; k++) snprintf(id + k * 2, 3, "%02x", s->rom[i][k]);
        cJSON_AddItemToArray(a, cJSON_CreateString(id));
    }
    cJSON_AddNumberToObject(o, "crc_errors", s->errors);
    if (!s->n) cJSON_AddStringToObject(o, "error", "датчик не отвечает: проверьте подтяжку 4,7 кОм к 3,3 В");
}

const mod_drv_t DRV_DS18B20 = {.type = "ds18b20", .outs = DS_OUTS, .check = ds_check, .gpios = ds_gpios, .start = ds_start, .stop = ds_stop, .tick = ds_tick, .out = ds_out, .info = ds_info};

/* ================================================================== DHT11 / DHT22 */

typedef struct {
    int g, interval, phase_ms, step, errors;
    bool dht11, ok;
    float t, h;
} dht_t;

static const drv_out_t DHT_OUTS[] = {{"temp", 1}, {"hum", 1}, {"ok", 0}, {NULL, 0}};

static const char *dht_check(const cfg_t *c, const mod_cfg_t *m) { return drv_check_gpio(m, "pin", true, true, false, false); }

static void *dht_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    dht_t *s = drv_alloc(sizeof(dht_t));
    if (!s) DRV_ERR("no memory");
    s->g = drv_gpio(m, "pin");
    s->dht11 = !strcmp(drv_str(m, "model", "dht22"), "dht11");
    s->interval = (int)fmax(s->dht11 ? 1000 : 2000, drv_num(m, "interval_ms", 2500));
    gpio_config_t io = {.pin_bit_mask = 1ULL << s->g, .mode = GPIO_MODE_INPUT_OUTPUT_OD, .pull_up_en = 1};
    gpio_config(&io);
    gpio_set_level(s->g, 1);
    s->phase_ms = s->interval - 1000;   /* the sensor needs a second after power-up */
    return s;
}

static void dht_stop(void *st)
{
    dht_t *s = st;
    gpio_reset_pin(s->g);
    free(s);
}

/* waits while the line has `level`, returns microseconds or -1 on timeout */
static int wait_level(int g, int level, int max_us)
{
    int64_t t0 = esp_timer_get_time();
    while (gpio_get_level(g) == level) {
        if (esp_timer_get_time() - t0 > max_us) return -1;
    }
    return (int)(esp_timer_get_time() - t0);
}

static void dht_tick(void *st, uint32_t dt)
{
    dht_t *s = st;
    s->phase_ms += (int)dt;
    if (s->step == 0) {
        if (s->phase_ms < s->interval) return;
        gpio_set_level(s->g, 0);   /* start: low >= 1 ms (DHT11: 18 ms) */
        s->step = 1;
        s->phase_ms = 0;
        return;
    }
    if (s->phase_ms < (s->dht11 ? 20 : 2)) return;
    s->step = 0;
    s->phase_ms = 0;
    uint8_t d[5] = {0};
    bool good = true;
    taskENTER_CRITICAL(&s_mux);
    gpio_set_level(s->g, 1);
    esp_rom_delay_us(30);
    if (wait_level(s->g, 1, 100) < 0 || wait_level(s->g, 0, 100) < 0 || wait_level(s->g, 1, 100) < 0) good = false;
    for (int i = 0; good && i < 40; i++) {
        if (wait_level(s->g, 0, 80) < 0) { good = false; break; }
        int hi = wait_level(s->g, 1, 100);
        if (hi < 0) { good = false; break; }
        if (hi > 45) d[i / 8] |= (uint8_t)(1 << (7 - i % 8));
    }
    taskEXIT_CRITICAL(&s_mux);
    if (good && (uint8_t)(d[0] + d[1] + d[2] + d[3]) == d[4]) {
        if (s->dht11) {
            s->h = d[0] + d[1] / 10.0f;
            s->t = d[2] + (d[3] & 0x7F) / 10.0f;
        } else {
            s->h = ((d[0] << 8) | d[1]) / 10.0f;
            int16_t t = (int16_t)(((d[2] & 0x7F) << 8) | d[3]);
            s->t = (d[2] & 0x80 ? -t : t) / 10.0f;
        }
        s->ok = true;
    } else {
        s->errors++;
        s->ok = false;
    }
}

static float dht_out(void *st, int i)
{
    dht_t *s = st;
    return i == 0 ? s->t : i == 1 ? s->h : s->ok;
}

static void dht_info(void *st, cJSON *o)
{
    dht_t *s = st;
    cJSON_AddNumberToObject(o, "errors", s->errors);
    if (!s->ok) cJSON_AddStringToObject(o, "error", "нет ответа: DATA к пину, подтяжка 10 кОм к 3,3 В");
}

const mod_drv_t DRV_DHT = {.type = "dht", .outs = DHT_OUTS, .check = dht_check, .gpios = ds_gpios, .start = dht_start, .stop = dht_stop, .tick = dht_tick, .out = dht_out, .info = dht_info};

/* ================================================================== I2C climate sensors */

enum { ENV_NONE, ENV_BME280, ENV_BMP280, ENV_AHT20, ENV_SHT3X };
static const char *const ENV_NAMES[] = {"—", "BME280", "BMP280", "AHT20", "SHT3x"};

typedef struct {
    i2c_master_dev_handle_t dev;
    uint32_t gen;
    int chip, interval, phase_ms, step, errors;
    uint8_t addr, want_addr;
    bool ok;
    float t, h, p;
    /* BME280 calibration */
    uint16_t T1, P1;
    int16_t T2, T3, P2, P3, P4, P5, P6, P7, P8, P9, H2, H4, H5;
    uint8_t H1, H3;
    int8_t H6;
    char want[8];
} env_t;

static const drv_out_t ENV_OUTS[] = {{"temp", 1}, {"hum", 1}, {"pressure", 1}, {"pressure_mmhg", 1}, {"ok", 0}, {NULL, 0}};

static esp_err_t env_wr(env_t *s, const uint8_t *b, size_t n)
{
    hw_i2c_lock();
    esp_err_t e = s->dev ? i2c_master_transmit(s->dev, b, n, 50) : ESP_FAIL;
    hw_i2c_unlock();
    return e;
}

static esp_err_t env_rd(env_t *s, uint8_t reg, uint8_t *b, size_t n, bool with_reg)
{
    hw_i2c_lock();
    esp_err_t e = !s->dev ? ESP_FAIL : with_reg ? i2c_master_transmit_receive(s->dev, &reg, 1, b, n, 50)
                                                : i2c_master_receive(s->dev, b, n, 50);
    hw_i2c_unlock();
    return e;
}

static const char *env_check(const cfg_t *c, const mod_cfg_t *m)
{
    for (int i = 0; i < c->npins; i++) if (c->pins[i].type == PIN_I2C) return NULL;
    return "add an I2C pin entry (SDA + SCL) first";
}

static bool env_detect(env_t *s)
{
    static const struct { uint8_t addr; int chip; } probe[] = {
        {0x76, ENV_BME280}, {0x77, ENV_BME280}, {0x38, ENV_AHT20}, {0x44, ENV_SHT3X}, {0x45, ENV_SHT3X}};
    for (size_t i = 0; i < sizeof(probe) / sizeof(probe[0]); i++) {
        if (s->want_addr && probe[i].addr != s->want_addr) continue;
        if (strcmp(s->want, "auto")) {
            bool bme = !strcmp(s->want, "bme280") || !strcmp(s->want, "bmp280");
            if ((bme && probe[i].chip != ENV_BME280) || (!strcmp(s->want, "aht20") && probe[i].chip != ENV_AHT20) ||
                (!strcmp(s->want, "sht3x") && probe[i].chip != ENV_SHT3X)) continue;
        }
        s->dev = hw_i2c_add(probe[i].addr, 100000);
        if (!s->dev) continue;
        s->addr = probe[i].addr;
        s->chip = probe[i].chip;
        if (s->chip == ENV_BME280) {
            uint8_t id = 0;
            env_rd(s, 0xD0, &id, 1, true);
            if (id != 0x60 && id != 0x58) { hw_i2c_remove(s->dev); s->dev = NULL; continue; }
            s->chip = id == 0x60 ? ENV_BME280 : ENV_BMP280;
            uint8_t c[26], h[7];
            env_rd(s, 0x88, c, 26, true);
            s->T1 = (uint16_t)(c[0] | c[1] << 8); s->T2 = (int16_t)(c[2] | c[3] << 8); s->T3 = (int16_t)(c[4] | c[5] << 8);
            s->P1 = (uint16_t)(c[6] | c[7] << 8); s->P2 = (int16_t)(c[8] | c[9] << 8); s->P3 = (int16_t)(c[10] | c[11] << 8);
            s->P4 = (int16_t)(c[12] | c[13] << 8); s->P5 = (int16_t)(c[14] | c[15] << 8); s->P6 = (int16_t)(c[16] | c[17] << 8);
            s->P7 = (int16_t)(c[18] | c[19] << 8); s->P8 = (int16_t)(c[20] | c[21] << 8); s->P9 = (int16_t)(c[22] | c[23] << 8);
            s->H1 = c[25];
            if (s->chip == ENV_BME280) {
                env_rd(s, 0xE1, h, 7, true);
                s->H2 = (int16_t)(h[0] | h[1] << 8); s->H3 = h[2];
                s->H4 = (int16_t)((h[3] << 4) | (h[4] & 0x0F)); s->H5 = (int16_t)((h[5] << 4) | (h[4] >> 4));
                s->H6 = (int8_t)h[6];
                const uint8_t hum[] = {0xF2, 0x01};
                env_wr(s, hum, 2);
            }
            const uint8_t cfgr[] = {0xF5, 0xA0}, meas[] = {0xF4, 0x27};   /* standby 1 s, x1, normal mode */
            env_wr(s, cfgr, 2);
            env_wr(s, meas, 2);
        } else if (s->chip == ENV_AHT20) {
            uint8_t st = 0;
            env_rd(s, 0, &st, 1, false);
            if (!(st & 0x08)) {
                const uint8_t init[] = {0xBE, 0x08, 0x00};
                env_wr(s, init, 3);
            }
        }
        return true;
    }
    return false;
}

static void *env_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    env_t *s = drv_alloc(sizeof(env_t));
    if (!s) DRV_ERR("no memory");
    snprintf(s->want, sizeof(s->want), "%s", drv_str(m, "chip", "auto"));
    s->want_addr = (uint8_t)drv_num(m, "addr", 0);
    s->interval = (int)fmax(500, drv_num(m, "interval_ms", 2000));
    s->gen = hw_i2c_generation();
    env_detect(s);
    s->phase_ms = s->interval;
    return s;
}

static void env_stop(void *st)
{
    env_t *s = st;
    hw_i2c_remove(s->dev);
    free(s);
}

static void bme_compute(env_t *s, const uint8_t *d)
{
    int32_t adc_p = (d[0] << 12) | (d[1] << 4) | (d[2] >> 4);
    int32_t adc_t = (d[3] << 12) | (d[4] << 4) | (d[5] >> 4);
    int32_t adc_h = (d[6] << 8) | d[7];
    int32_t v1 = ((((adc_t >> 3) - ((int32_t)s->T1 << 1))) * s->T2) >> 11;
    int32_t v2 = (((((adc_t >> 4) - (int32_t)s->T1) * ((adc_t >> 4) - (int32_t)s->T1)) >> 12) * s->T3) >> 14;
    int32_t t_fine = v1 + v2;
    s->t = ((t_fine * 5 + 128) >> 8) / 100.0f;
    int64_t p1 = (int64_t)t_fine - 128000;
    int64_t p2 = p1 * p1 * s->P6 + ((p1 * s->P5) << 17) + (((int64_t)s->P4) << 35);
    p1 = ((p1 * p1 * s->P3) >> 8) + ((p1 * s->P2) << 12);
    p1 = (((((int64_t)1) << 47) + p1) * s->P1) >> 33;
    if (p1) {
        int64_t p = 1048576 - adc_p;
        p = (((p << 31) - p2) * 3125) / p1;
        p1 = (((int64_t)s->P9) * (p >> 13) * (p >> 13)) >> 25;
        p2 = (((int64_t)s->P8) * p) >> 19;
        p = ((p + p1 + p2) >> 8) + (((int64_t)s->P7) << 4);
        s->p = (float)(p / 256.0 / 100.0);   /* hPa */
    }
    if (s->chip == ENV_BME280) {
        int32_t h = t_fine - 76800;
        h = (((((adc_h << 14) - (((int32_t)s->H4) << 20) - (((int32_t)s->H5) * h)) + 16384) >> 15) *
             (((((((h * ((int32_t)s->H6)) >> 10) * (((h * ((int32_t)s->H3)) >> 11) + 32768)) >> 10) + 2097152) *
                   ((int32_t)s->H2) + 8192) >> 14));
        h = h - (((((h >> 15) * (h >> 15)) >> 7) * ((int32_t)s->H1)) >> 4);
        h = h < 0 ? 0 : h > 419430400 ? 419430400 : h;
        s->h = (h >> 12) / 1024.0f;
    }
}

static void env_tick(void *st, uint32_t dt)
{
    env_t *s = st;
    s->phase_ms += (int)dt;
    if (s->gen != hw_i2c_generation()) { s->dev = NULL; s->gen = hw_i2c_generation(); }
    if (s->step == 0) {
        if (s->phase_ms < s->interval) return;
        s->phase_ms = 0;
        if (!s->dev && !env_detect(s)) { s->ok = false; return; }
        if (s->chip == ENV_AHT20) {
            const uint8_t go[] = {0xAC, 0x33, 0x00};
            s->step = env_wr(s, go, 3) == ESP_OK ? 1 : 0;
        } else if (s->chip == ENV_SHT3X) {
            const uint8_t go[] = {0x24, 0x00};
            s->step = env_wr(s, go, 2) == ESP_OK ? 1 : 0;
        } else {
            s->step = 1;
        }
        if (!s->step) { s->ok = false; s->errors++; }
        return;
    }
    if (s->phase_ms < (s->chip == ENV_AHT20 ? 90 : 20)) return;
    s->step = 0;
    uint8_t d[8];
    esp_err_t e;
    if (s->chip == ENV_BME280 || s->chip == ENV_BMP280) {
        e = env_rd(s, 0xF7, d, 8, true);
        if (e == ESP_OK) bme_compute(s, d);
    } else if (s->chip == ENV_AHT20) {
        e = env_rd(s, 0, d, 7, false);
        if (e == ESP_OK && !(d[0] & 0x80)) {
            uint32_t hr = ((uint32_t)d[1] << 12) | ((uint32_t)d[2] << 4) | (d[3] >> 4);
            uint32_t tr = ((uint32_t)(d[3] & 0x0F) << 16) | ((uint32_t)d[4] << 8) | d[5];
            s->h = hr * 100.0f / 1048576.0f;
            s->t = tr * 200.0f / 1048576.0f - 50;
        }
    } else {
        e = env_rd(s, 0, d, 6, false);
        if (e == ESP_OK) {
            s->t = -45 + 175 * ((d[0] << 8) | d[1]) / 65535.0f;
            s->h = 100 * ((d[3] << 8) | d[4]) / 65535.0f;
        }
    }
    s->ok = e == ESP_OK;
    if (!s->ok) { s->errors++; hw_i2c_remove(s->dev); s->dev = NULL; }
}

static float env_out(void *st, int i)
{
    env_t *s = st;
    switch (i) {
    case 0: return s->t;
    case 1: return s->h;
    case 2: return s->p;
    case 3: return s->p * 0.750062f;
    default: return s->ok;
    }
}

static void env_info(void *st, cJSON *o)
{
    env_t *s = st;
    cJSON_AddStringToObject(o, "chip", ENV_NAMES[s->chip]);
    char a[8];
    snprintf(a, sizeof(a), "0x%02X", s->addr);
    if (s->dev) cJSON_AddStringToObject(o, "addr", a);
    cJSON_AddNumberToObject(o, "errors", s->errors);
    if (!s->dev) cJSON_AddStringToObject(o, "error", "датчик не найден на шине I2C");
}

const mod_drv_t DRV_I2C_ENV = {.type = "i2c_env", .outs = ENV_OUTS, .check = env_check, .start = env_start, .stop = env_stop, .tick = env_tick, .out = env_out, .info = env_info};

/* ================================================================== HC-SR04 distance */

typedef struct {
    int trig, echo, interval, phase_ms, misses;
    volatile int64_t rise, fall;
    float cm, smooth;
    bool ok;
} dist_t;

static const drv_out_t DIST_OUTS[] = {{"cm", 1}, {"ok", 0}, {NULL, 0}};

static const char *dist_check(const cfg_t *c, const mod_cfg_t *m)
{
    const char *e = drv_check_gpio(m, "trig", true, true, false, false);
    return e ? e : drv_check_gpio(m, "echo", true, false, false, false);
}

static int dist_gpios(const mod_cfg_t *m, int *o, int max)
{
    int n = drv_add_gpio(o, 0, max, drv_gpio(m, "trig"));
    return drv_add_gpio(o, n, max, drv_gpio(m, "echo"));
}

static void dist_isr(void *arg)
{
    dist_t *s = arg;
    int64_t t = esp_timer_get_time();
    if (gpio_get_level(s->echo)) s->rise = t;
    else s->fall = t;
}

static void *dist_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    dist_t *s = drv_alloc(sizeof(dist_t));
    if (!s) DRV_ERR("no memory");
    s->trig = drv_gpio(m, "trig");
    s->echo = drv_gpio(m, "echo");
    s->interval = (int)fmax(60, drv_num(m, "interval_ms", 200));
    gpio_config_t o = {.pin_bit_mask = 1ULL << s->trig, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&o);
    gpio_set_level(s->trig, 0);
    gpio_config_t i = {.pin_bit_mask = 1ULL << s->echo, .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_ANYEDGE};
    gpio_config(&i);
    hw_isr_service();
    gpio_isr_handler_add(s->echo, dist_isr, s);
    return s;
}

static void dist_stop(void *st)
{
    dist_t *s = st;
    gpio_isr_handler_remove(s->echo);
    gpio_reset_pin(s->trig);
    gpio_reset_pin(s->echo);
    free(s);
}

static void dist_tick(void *st, uint32_t dt)
{
    dist_t *s = st;
    s->phase_ms += (int)dt;
    if (s->phase_ms < s->interval) return;
    s->phase_ms = 0;
    /* result of the previous ping */
    int64_t w = s->fall - s->rise;
    if (s->rise && s->fall > s->rise && w < 30000) {
        s->cm = w / 58.0f;
        s->smooth = s->ok ? s->smooth * 0.6f + s->cm * 0.4f : s->cm;
        s->ok = true;
        s->misses = 0;
    } else if (++s->misses > 3) {
        s->ok = false;
    }
    s->rise = s->fall = 0;
    gpio_set_level(s->trig, 1);
    esp_rom_delay_us(12);
    gpio_set_level(s->trig, 0);
}

static float dist_out(void *st, int i)
{
    dist_t *s = st;
    return i == 0 ? roundf(s->smooth * 10) / 10 : s->ok;
}

static void dist_info(void *st, cJSON *o)
{
    dist_t *s = st;
    if (!s->ok) cJSON_AddStringToObject(o, "error", "нет эха: ECHO через делитель 5 → 3,3 В, питание датчика 5 В");
}

const mod_drv_t DRV_DISTANCE = {.type = "distance", .outs = DIST_OUTS, .check = dist_check, .gpios = dist_gpios, .start = dist_start, .stop = dist_stop, .tick = dist_tick, .out = dist_out, .info = dist_info};

/* ================================================================== current (ACS712 / SCT-013) */

typedef struct {
    int g, interval, phase_ms, sig_v;
    adc_oneshot_unit_handle_t unit;
    adc_channel_t ch;
    adc_cali_handle_t cali;
    float mv_per_a, divider, volts, cal, amps, watts, kwh, zero_mv;
    bool ac, ok;
} cur_t;

static const drv_out_t CUR_OUTS[] = {{"amps", 1}, {"watts", 1}, {"kwh", 1}, {"ok", 0}, {NULL, 0}};

static const char *cur_check(const cfg_t *c, const mod_cfg_t *m) { return drv_check_gpio(m, "pin", true, false, false, true); }

static void *cur_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    cur_t *s = drv_alloc(sizeof(cur_t));
    if (!s) DRV_ERR("no memory");
    s->g = drv_gpio(m, "pin");
    adc_unit_t u;
    if (adc_oneshot_io_to_channel(s->g, &u, &s->ch) != ESP_OK) { int g = s->g; free(s); DRV_ERR("GPIO%d has no ADC", g); }
    s->unit = io_adc_unit(u);
    if (!s->unit) { free(s); DRV_ERR("ADC busy"); }
    adc_oneshot_chan_cfg_t cc = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    adc_oneshot_config_channel(s->unit, s->ch, &cc);
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cal = {.unit_id = u, .chan = s->ch, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_cali_create_scheme_curve_fitting(&cal, &s->cali) != ESP_OK) s->cali = NULL;
#else
    adc_cali_line_fitting_config_t cal = {.unit_id = u, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_cali_create_scheme_line_fitting(&cal, &s->cali) != ESP_OK) s->cali = NULL;
#endif
    const char *model = drv_str(m, "sensor", "acs712_20a");
    s->mv_per_a = !strcmp(model, "acs712_5a") ? 185 : !strcmp(model, "acs712_30a") ? 66
                : !strcmp(model, "acs712_20a") ? 100 : (float)drv_num(m, "mv_per_a", 100);
    s->divider = (float)fmax(1, drv_num(m, "divider", 1));   /* 5 V output through a divider */
    s->cal = (float)drv_num(m, "cal", 1);
    s->ac = !strcmp(drv_str(m, "mode", "ac"), "ac");
    s->volts = (float)drv_num(m, "volts", 230);
    s->sig_v = drv_signal(c, m, "volts_signal");
    s->interval = (int)fmax(250, drv_num(m, "interval_ms", 1000));
    s->zero_mv = (float)drv_num(m, "zero_mv", 0);   /* DC: 0 = the first reading (no current at start) */
    return s;
}

static void cur_stop(void *st)
{
    cur_t *s = st;
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    if (s->cali) adc_cali_delete_scheme_curve_fitting(s->cali);
#else
    if (s->cali) adc_cali_delete_scheme_line_fitting(s->cali);
#endif
    free(s);
}

static void cur_tick(void *st, uint32_t dt)
{
    cur_t *s = st;
    s->phase_ms += (int)dt;
    if (s->phase_ms < s->interval) return;
    float hours = s->phase_ms / 3600000.0f;
    s->phase_ms = 0;
    /* 100 samples over 40 ms: two mains periods at 50 Hz */
    enum { N = 100 };
    float sum = 0, sum2 = 0;
    int n = 0;
    for (int k = 0; k < N; k++) {
        int raw, mv;
        if (adc_oneshot_read(s->unit, s->ch, &raw) == ESP_OK) {
            if (!s->cali || adc_cali_raw_to_voltage(s->cali, raw, &mv) != ESP_OK) mv = raw * 2500 / 8191;
            float v = mv * s->divider;
            sum += v;
            sum2 += v * v;
            n++;
        }
        esp_rom_delay_us(400);
    }
    if (n < N / 2) { s->ok = false; return; }
    float mean = sum / n;
    float a;
    if (s->ac) {
        float var = sum2 / n - mean * mean;
        a = sqrtf(var > 0 ? var : 0) / s->mv_per_a;
    } else {
        if (!s->zero_mv) s->zero_mv = mean;
        a = (mean - s->zero_mv) / s->mv_per_a;
    }
    a *= s->cal;
    if (fabsf(a) < 0.03f) a = 0;   /* noise */
    s->amps = a;
    float v = s->sig_v >= 0 ? sig_value(s->sig_v) : s->volts;
    s->watts = fabsf(a) * v;
    s->kwh += s->watts * hours / 1000.0f;
    s->ok = true;
}

static float cur_out(void *st, int i)
{
    cur_t *s = st;
    return i == 0 ? roundf(s->amps * 100) / 100 : i == 1 ? roundf(s->watts) : i == 2 ? s->kwh : s->ok;
}

static const char *cur_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    cur_t *s = st;
    if (!strcmp(action, "reset_energy")) { s->kwh = 0; return NULL; }
    if (!strcmp(action, "zero")) { s->zero_mv = 0; return NULL; }   /* DC: no current now, take this as zero */
    return "current: reset_energy / zero";
}

static void cur_save(void *st, cJSON *o) { cJSON_AddNumberToObject(o, "_kwh", ((cur_t *)st)->kwh); }
static void cur_restore(void *st, cJSON *o) { cur_t *s = st; s->kwh = (float)st_num(o, "_kwh", 0); }

const mod_drv_t DRV_CURRENT = {.type = "current", .outs = CUR_OUTS, .check = cur_check, .gpios = ds_gpios, .start = cur_start, .stop = cur_stop, .tick = cur_tick, .out = cur_out, .cmd = cur_cmd, .save = cur_save, .restore = cur_restore};
