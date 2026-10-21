#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "clock.h"
#include "inverter.h"
#include "settings.h"

static const char *TAG = "inverter";

#define UART_PORT  UART_NUM_1
#define BUF_SIZE   512

static const uint8_t UART_PINS[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 13, 14, 15, 16, 17, 18, 21,
                                    33, 34, 35, 36, 37, 38, 39, 40};

static SemaphoreHandle_t s_lock;
static volatile bool s_changed = true;
static int s_gs[GS_COUNT];
static int s_mode_code = -1;           /* MOD: 0 power on, 1 standby, 2 bypass, 3 battery, 4 fault, 5 hybrid */
static int64_t s_updated_us;
static uint32_t s_frames, s_crc_errors, s_bad_frames;
static char s_last_raw[128];
static uint8_t s_rx[BUF_SIZE];
static size_t s_rx_len;
static bool s_uart_on;

/* ------------------------------------------------------------------ CRC */

static uint16_t crc_pi(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;
    while (n--) {
        crc ^= (uint16_t)(*p++) << 8;
        for (int i = 0; i < 8; i++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    uint8_t hi = crc >> 8, lo = crc & 0xFF;
    /* the protocol avoids '(' CR LF inside the CRC bytes */
    if (hi == 0x28 || hi == 0x0D || hi == 0x0A) hi++;
    if (lo == 0x28 || lo == 0x0D || lo == 0x0A) lo++;
    return (uint16_t)(hi << 8 | lo);
}

/* "^P005GS" -> "^P005GS<crc hi><crc lo>\r" */
static size_t make_query(char *out, const char *cmd)
{
    size_t n = (size_t)sprintf(out, "^P%03u%s", (unsigned)(strlen(cmd) + 3), cmd);
    uint16_t c = crc_pi((const uint8_t *)out, n);
    out[n++] = (char)(c >> 8);
    out[n++] = (char)(c & 0xFF);
    out[n++] = '\r';
    return n;
}

/* ------------------------------------------------------------------ parsing */

static void handle_frame(const uint8_t *f, size_t len)
{
    /* f = "^Dnnn<data><crc hi><crc lo>\r" */
    const settings_t *s = settings_get();
    if (len < 8) return;
    size_t data_len = len - 5 - 3;
    uint16_t want = (uint16_t)(f[len - 3] << 8 | f[len - 2]);
    bool crc_ok = crc_pi(f, len - 3) == want;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (data_len > 10) {   /* keep the last GS (not the short MOD reply) for debugging */
        size_t raw = data_len < sizeof(s_last_raw) - 1 ? data_len : sizeof(s_last_raw) - 1;
        memcpy(s_last_raw, f + 5, raw);
        s_last_raw[raw] = 0;
    }
    if (!crc_ok) {
        s_crc_errors++;
        if (s->inverter.check_crc) {
            xSemaphoreGive(s_lock);
            return;
        }
    }

    char data[128];
    size_t dl = data_len < sizeof(data) - 1 ? data_len : sizeof(data) - 1;
    memcpy(data, f + 5, dl);
    data[dl] = 0;

    int commas = 0;
    for (size_t i = 0; i < dl; i++) commas += data[i] == ',';
    if (commas == GS_COUNT - 1) {
        /* general status: 28 comma-separated numbers (empty = 0) */
        char *p = data;
        for (int i = 0; i < GS_COUNT; i++) {
            char *comma = strchr(p, ',');
            if (comma) *comma = 0;
            s_gs[i] = atoi(p);
            p = comma ? comma + 1 : p + strlen(p);
        }
        s_updated_us = esp_timer_get_time();
        s_frames++;
    } else if (commas == 0 && dl == 2) {
        s_mode_code = atoi(data);   /* MOD reply */
        s_frames++;
    } else {
        s_bad_frames++;   /* another reply (e.g. ^1 / ^0 for settings) or garbage */
    }
    xSemaphoreGive(s_lock);
}

/* Feeds raw bytes from the COM port (or the simulator) and cuts out frames. */
static void feed(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s_rx_len >= BUF_SIZE) s_rx_len = 0;   /* garbage without frames: start over */
        s_rx[s_rx_len++] = b[i];
        if (b[i] != '\r') continue;
        /* a frame ends with CR: find its "^D" start */
        for (size_t st = 0; st + 5 <= s_rx_len; st++) {
            if (s_rx[st] != '^' || s_rx[st + 1] != 'D') continue;
            int declared = (s_rx[st + 2] - '0') * 100 + (s_rx[st + 3] - '0') * 10 + (s_rx[st + 4] - '0');
            size_t len = s_rx_len - st;
            if (declared >= 3 && (size_t)declared + 5 == len) handle_frame(s_rx + st, len);
            else {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_bad_frames++;
                xSemaphoreGive(s_lock);
            }
            break;
        }
        s_rx_len = 0;
    }
}

/* ------------------------------------------------------------------ simulator */

static double s_sim_soc = 72.0;   /* % */
static volatile bool s_sim_kick;

static const char *const SIM_KEYS[SIM_COUNT] = {
    "pv_w", "pv_v", "grid", "out_w", "temp_inv", "load_pct", "grid_v", "grid_hz",
    "bat_v", "bat_chg_a", "bat_dis_a", "out_v", "out_hz", "out_va", "bat_cap",
};
/* values in 0.1 units in the frame (V, Hz) */
static const uint8_t SIM_TENTH[SIM_COUNT] = {0, 1, 0, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0};
/* allowed range of a hand-set value (frame units) */
static const int32_t SIM_MIN[SIM_COUNT] = {0, 0, 0, 0, -20, 0, 0, 0, 400, 0, 0, 0, 0, 0, 0};
static const int32_t SIM_MAX[SIM_COUNT] = {9999, 5000, 1, 9999, 120, 200, 3000, 700, 540, 300, 300, 3000, 700, 9999, 100};

static bool man(int k)
{
    return settings_get()->inv_sim.manual & (1u << k);
}

static double sv(int k, double automatic)
{
    if (!man(k)) return automatic;
    int32_t v = settings_get()->inv_sim.v[k];
    return SIM_TENTH[k] ? v / 10.0 : v;
}

/* One GS frame from the daily model; any value set by hand in the app replaces the
 * model, and the values that depend on it follow (battery current from solar
 * minus load, load % from VA, ...). */
static size_t sim_frame(char out[128], int *mod)
{
    const inverter_cfg_t *c = &settings_get()->inverter;
    double hours;
    if (clock_valid()) {
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        hours = tm.tm_hour + tm.tm_min / 60.0 + tm.tm_sec / 3600.0;
    } else {
        hours = fmod(esp_timer_get_time() / 1e6 / 25.0, 24.0);   /* no clock: a "day" every 10 min */
    }
    double secs = esp_timer_get_time() / 1e6;
    double noise = ((int)(esp_random() % 200) - 100) / 100.0;
    double sun = (hours > 6 && hours < 20) ? sin(M_PI * (hours - 6) / 14.0) : 0;

    double pv = sv(SIM_PV_W, sun > 0 ? sun * 3300 + noise * 80 : 0);
    if (pv < 0) pv = 0;
    double pv_v = sv(SIM_PV_V, pv > 0 ? 300 + sun * 55 + noise : 0);
    bool grid = sv(SIM_GRID, !(hours > 2.0 && hours < 2.5)) != 0;   /* auto: a short outage at night */
    double load = sv(SIM_OUT_W, 650 + 350 * sin(secs / 90.0) + (((int)secs / 47) % 5 == 0 ? 900 : 0) + noise * 40);
    if (load < 0) load = 0;
    double va = sv(SIM_OUT_VA, load * 1.08);
    double rated = c->rated_va ? c->rated_va : 5000;
    double pct = sv(SIM_LOAD_PCT, va * 100 / rated);
    if (man(SIM_SOC)) s_sim_soc = settings_get()->inv_sim.v[SIM_SOC];

    /* energy flow: solar -> load -> battery -> grid (import / export) */
    double net = pv - load;
    double to_bat = 0, grid_w = 0;   /* grid_w > 0 import, < 0 export */
    if (net >= 0) {
        if (s_sim_soc < 99.5) to_bat = net;
        else if (grid && c->feed_grid) grid_w = -net;   /* battery full: surplus to the grid */
    } else {
        if (s_sim_soc > 20 || !grid) to_bat = net;      /* battery covers the deficit */
        else grid_w = -net;                              /* battery low: take from the grid */
    }
    if (!man(SIM_SOC)) {
        s_sim_soc += to_bat / 4800.0 * (2.0 / 3600.0) * 100 * 20;   /* 48 V 100 Ah, sped up x20 */
        if (s_sim_soc > 100) s_sim_soc = 100;
        if (s_sim_soc < 5) s_sim_soc = 5;
    }
    double bat_v = sv(SIM_BAT_V, 46.0 + s_sim_soc * 0.075 + (to_bat > 0 ? 0.8 : (to_bat < 0 ? -0.3 : 0)));
    if (bat_v > 54.0) bat_v = 54.0;   /* 48 V bank: 54 V max */
    double chg = sv(SIM_CHG_A, to_bat > 0 ? to_bat / bat_v : 0);
    double dis = sv(SIM_DIS_A, to_bat < 0 ? -to_bat / bat_v : 0);
    double grid_v = sv(SIM_GRID_V, grid ? 230.4 + noise * 2 : 0);
    double grid_hz = sv(SIM_GRID_HZ, grid ? 50.0 + noise * 0.05 : 0);
    double out_v = sv(SIM_OUT_V, 230.0);
    double out_hz = sv(SIM_OUT_HZ, 50.0);
    double temp = sv(SIM_TEMP, 31 + load / 160 + sun * 7);

    int gs[GS_COUNT] = {0};
    gs[GS_GRID_V] = (int)(grid_v * 10);
    gs[GS_GRID_HZ] = (int)(grid_hz * 10 + 0.5);
    gs[GS_OUT_V] = (int)(out_v * 10);
    gs[GS_OUT_HZ] = (int)(out_hz * 10 + 0.5);
    gs[GS_OUT_W] = (int)load;
    gs[GS_OUT_VA] = (int)va;
    gs[GS_LOAD_PCT] = (int)(pct + 0.5);
    gs[GS_BAT_V] = (int)(bat_v * 10 + 0.5);
    gs[GS_BAT_SCC_V] = pv > 0 ? gs[GS_BAT_V] + 2 : 0;
    gs[GS_BAT_DIS_A] = (int)(dis + 0.5);
    gs[GS_BAT_CHG_A] = (int)(chg + 0.5);
    gs[GS_BAT_CAP] = (int)(s_sim_soc + 0.5);
    gs[GS_TEMP_INV] = (int)temp;
    gs[GS_TEMP_MPPT1] = (int)(29 + sun * 14);
    gs[GS_PV1_W] = (int)pv;
    gs[GS_PV1_V] = (int)(pv_v * 10);
    gs[GS_MPPT1_ST] = pv > 50 ? 2 : (pv_v > 0 ? 1 : 0);
    gs[GS_LOAD_ON] = 1;
    gs[GS_BAT_DIR] = chg >= 1 ? 1 : (dis >= 1 ? 2 : 0);   /* 1 charge, 2 discharge */
    gs[GS_DCAC_DIR] = 2;
    gs[GS_LINE_DIR] = grid_w > 20 ? 1 : (grid_w < -20 ? 2 : 0);   /* 1 from the grid, 2 to the grid */
    *mod = !grid ? 3 : (pv > 50 ? 5 : 2);

    /* exactly the PI18 field widths: 103 data chars -> "^D106" */
    static const uint8_t W[GS_COUNT] = {4, 3, 4, 3, 4, 4, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 1, 1, 1, 1, 1, 1, 1, 1};
    char data[160];
    size_t n = 0;
    for (int i = 0; i < GS_COUNT && n < sizeof(data); i++) {
        int v = gs[i] < 0 ? 0 : gs[i];
        int maxv = 1;
        for (int k = 0; k < W[i]; k++) maxv *= 10;
        if (v >= maxv) v = maxv - 1;
        n += (size_t)snprintf(data + n, sizeof(data) - n, "%s%0*d", i ? "," : "", (int)W[i], v);
    }
    size_t len = (size_t)snprintf(out, 120, "^D%03u%s", (unsigned)(n + 3), data);
    uint16_t cr = crc_pi((const uint8_t *)out, len);
    out[len++] = (char)(cr >> 8);
    out[len++] = (char)(cr & 0xFF);
    out[len++] = '\r';
    return len;
}

const char *inverter_sim_from_json(inverter_sim_t *sim, cJSON *values)
{
    cJSON *it;
    cJSON_ArrayForEach(it, values) {
        int k = -1;
        for (int i = 0; i < SIM_COUNT; i++) {
            if (!strcmp(it->string, SIM_KEYS[i])) k = i;
        }
        if (k < 0) return "unknown simulator value";
        if (cJSON_IsNull(it)) {
            sim->manual &= ~(1u << k);
            continue;
        }
        double d;
        if (cJSON_IsBool(it)) d = cJSON_IsTrue(it);
        else if (cJSON_IsNumber(it)) d = it->valuedouble;
        else return "simulator value: number, true/false or null (= auto)";
        int32_t v = (int32_t)(SIM_TENTH[k] ? d * 10 + (d >= 0 ? 0.5 : -0.5) : d + (d >= 0 ? 0.5 : -0.5));
        if (v < SIM_MIN[k]) v = SIM_MIN[k];
        if (v > SIM_MAX[k]) v = SIM_MAX[k];
        sim->v[k] = v;
        sim->manual |= 1u << k;
    }
    return NULL;
}

void inverter_sim_changed(void)
{
    s_sim_kick = true;
}

static void sim_json(cJSON *o)
{
    const inverter_sim_t *sim = &settings_get()->inv_sim;
    cJSON *j = cJSON_AddObjectToObject(o, "sim");
    for (int k = 0; k < SIM_COUNT; k++) {
        if (!(sim->manual & (1u << k))) cJSON_AddNullToObject(j, SIM_KEYS[k]);
        else if (k == SIM_GRID) cJSON_AddBoolToObject(j, SIM_KEYS[k], sim->v[k] != 0);
        else cJSON_AddNumberToObject(j, SIM_KEYS[k], SIM_TENTH[k] ? sim->v[k] / 10.0 : sim->v[k]);
    }
}

static size_t sim_mod_frame(char *out, int mod)
{
    size_t len = (size_t)sprintf(out, "^D005%02d", mod);
    uint16_t c = crc_pi((const uint8_t *)out, len);
    out[len++] = (char)(c >> 8);
    out[len++] = (char)(c & 0xFF);
    out[len++] = '\r';
    return len;
}

/* ------------------------------------------------------------------ task */

static void uart_close(void)
{
    if (s_uart_on) {
        uart_driver_delete(UART_PORT);
        s_uart_on = false;
    }
}

static void uart_open(const inverter_cfg_t *c)
{
    uart_close();
    uart_config_t u = {
        .baud_rate = 2400,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_driver_install(UART_PORT, 1024, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGE(TAG, "UART driver install failed");
        return;
    }
    uart_param_config(UART_PORT, &u);
    uart_set_pin(UART_PORT, c->tx_pin, c->rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    s_uart_on = true;
    ESP_LOGI(TAG, "COM port: TX GPIO%u, RX GPIO%u, 2400 8N1, %s", (unsigned)c->tx_pin, (unsigned)c->rx_pin,
             c->poll ? "polling the inverter" : "listening only");
}

static void inverter_task(void *arg)
{
    int64_t next_query = 0;
    uint32_t q = 0;
    while (1) {
        const inverter_cfg_t *c = &settings_get()->inverter;
        if (s_changed) {
            s_changed = false;
            s_rx_len = 0;
            if (c->mode == INV_UART) uart_open(c);
            else uart_close();
            if (c->mode == INV_SIM) ESP_LOGI(TAG, "simulator on (no inverter needed)");
            next_query = 0;
        }
        int64_t now = esp_timer_get_time();
        uint32_t interval = c->interval_ms < 1000 ? 1000 : c->interval_ms;

        if (c->mode == INV_SIM) {
            if (s_sim_kick) {
                s_sim_kick = false;
                next_query = 0;
                q = 0;   /* also a MOD frame: the working mode follows right away */
            }
            if (now >= next_query) {
                next_query = now + (int64_t)interval * 1000;
                char f[128];
                int mod;
                size_t n = sim_frame(f, &mod);
                feed((const uint8_t *)f, n);            /* the same parser as for the COM port */
                if (q++ % 6 == 0) {
                    n = sim_mod_frame(f, mod);
                    feed((const uint8_t *)f, n);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        } else if (c->mode == INV_UART && s_uart_on) {
            if (c->poll && now >= next_query) {
                next_query = now + (int64_t)interval * 1000;
                char f[16];
                size_t n = make_query(f, q++ % 6 == 0 ? "MOD" : "GS");
                uart_write_bytes(UART_PORT, f, n);
            }
            uint8_t b[128];
            int n = uart_read_bytes(UART_PORT, b, sizeof(b), pdMS_TO_TICKS(100));
            if (n > 0) feed(b, (size_t)n);
        } else {
            vTaskDelay(pdMS_TO_TICKS(300));
        }
    }
}

void inverter_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    xTaskCreate(inverter_task, "inverter", 4096, NULL, 5, NULL);
}

void inverter_config_changed(void)
{
    s_changed = true;
}

/* ------------------------------------------------------------------ access */

bool inverter_valid(void)
{
    const inverter_cfg_t *c = &settings_get()->inverter;
    if (c->mode == INV_OFF || !s_updated_us) return false;
    int64_t max_age = (int64_t)(c->interval_ms < 1000 ? 1000 : c->interval_ms) * 3000 + 5000000;
    return esp_timer_get_time() - s_updated_us < max_age;
}

int inverter_get(int field)
{
    return (field >= 0 && field < GS_COUNT) ? s_gs[field] : 0;
}

int inverter_battery_mv(void)
{
    return inverter_valid() ? s_gs[GS_BAT_V] * 100 : -1;
}

bool inverter_pin_allowed(int pin)
{
    for (size_t i = 0; i < sizeof(UART_PINS); i++) {
        if (UART_PINS[i] == pin) return true;
    }
    return false;
}

bool inverter_uses_pin(int pin)
{
    const inverter_cfg_t *c = &settings_get()->inverter;
    return c->mode != INV_OFF && (pin == (int)c->tx_pin || pin == (int)c->rx_pin);
}

static const char *mode_str(uint32_t m)
{
    return m == INV_UART ? "uart" : m == INV_SIM ? "sim" : "off";
}

cJSON *inverter_status_json(void)
{
    const inverter_cfg_t *c = &settings_get()->inverter;
    cJSON *o = cJSON_CreateObject();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON_AddStringToObject(o, "mode", mode_str(c->mode));
    cJSON_AddBoolToObject(o, "feed_grid", c->feed_grid);
    cJSON_AddNumberToObject(o, "tx_pin", c->tx_pin);
    cJSON_AddNumberToObject(o, "rx_pin", c->rx_pin);
    bool ok = inverter_valid();
    cJSON_AddBoolToObject(o, "ok", ok);
    cJSON_AddNumberToObject(o, "age_ms", s_updated_us ? (double)((esp_timer_get_time() - s_updated_us) / 1000) : -1);
    cJSON_AddNumberToObject(o, "frames", s_frames);
    cJSON_AddNumberToObject(o, "crc_errors", s_crc_errors);
    cJSON_AddNumberToObject(o, "bad_frames", s_bad_frames);
    cJSON_AddStringToObject(o, "last_raw", s_last_raw);
    if (s_updated_us) {
        cJSON *d = cJSON_AddObjectToObject(o, "data");
        static const char *const names[GS_COUNT] = {
            "grid_v", "grid_hz", "out_v", "out_hz", "out_va", "out_w", "load_pct",
            "bat_v", "bat_scc_v", "bat_scc2_v", "bat_dis_a", "bat_chg_a", "bat_cap",
            "temp_inv", "temp_mppt1", "temp_mppt2", "pv1_w", "pv2_w", "pv1_v", "pv2_v",
            "cfg_changed", "mppt1", "mppt2", "load_on", "bat_dir", "dcac_dir", "line_dir", "parallel_id",
        };
        /* fields in 0.1 units */
        static const uint8_t tenth[GS_COUNT] = {1, 1, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0};
        for (int i = 0; i < GS_COUNT; i++) {
            cJSON_AddNumberToObject(d, names[i], tenth[i] ? s_gs[i] / 10.0 : s_gs[i]);
        }
        cJSON_AddNumberToObject(d, "pv_w", s_gs[GS_PV1_W] + s_gs[GS_PV2_W]);
        cJSON_AddNumberToObject(d, "work_mode", s_mode_code);
        cJSON_AddBoolToObject(d, "grid_ok", s_gs[GS_GRID_V] > 500);
        cJSON_AddStringToObject(d, "grid_flow", s_gs[GS_LINE_DIR] == 1 ? "import" : s_gs[GS_LINE_DIR] == 2 ? "export" : "none");
    }
    xSemaphoreGive(s_lock);
    return o;
}

cJSON *inverter_config_json(void)
{
    const settings_t *s = settings_get();
    const inverter_cfg_t *c = &s->inverter;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "mode", mode_str(c->mode));
    cJSON_AddNumberToObject(o, "tx_pin", c->tx_pin);
    cJSON_AddNumberToObject(o, "rx_pin", c->rx_pin);
    cJSON_AddBoolToObject(o, "poll", c->poll);
    cJSON_AddNumberToObject(o, "interval_ms", c->interval_ms);
    cJSON_AddBoolToObject(o, "check_crc", c->check_crc);
    cJSON_AddBoolToObject(o, "feed_grid", c->feed_grid);
    cJSON_AddNumberToObject(o, "rated_va", c->rated_va);
    sim_json(o);
    cJSON *pins = cJSON_AddArrayToObject(o, "uart_pins");
    for (size_t i = 0; i < sizeof(UART_PINS); i++) cJSON_AddItemToArray(pins, cJSON_CreateNumber(UART_PINS[i]));
    return o;
}
