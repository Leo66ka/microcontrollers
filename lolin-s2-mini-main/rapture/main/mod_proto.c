/*
 * Protocols: UART terminal / bridge, Modbus RTU master (RS-485), IR remote
 * (NEC, receive + send), I2C bus scanner, DMX512 lighting output.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "hw.h"
#include "mod_drv.h"
#include "sig.h"

static int uart_entry(const cfg_t *c, const mod_cfg_t *m) { return drv_pin(c, m, "uart", PIN_UART); }

static const char *need_uart(const cfg_t *c, const mod_cfg_t *m)
{
    return uart_entry(c, m) < 0 ? "add a UART pin entry (TX + RX) and choose it" : NULL;
}

/* ================================================================== UART terminal / bridge */

#define UL_LINES 10
#define UL_LEN   96

typedef struct {
    int port, tx_sig, tx_ms, tx_every;
    char fmt[48];
    char line[UL_LEN];
    int len;
    char ring[UL_LINES][UL_LEN];
    int head, count;
    uint32_t rx_bytes, lines;
    float value, last_tx;
    bool hex;
} ul_t;

static const drv_out_t UL_OUTS[] = {{"value", 1}, {"lines", 1}, {"rx_bytes", 1}, {NULL, 0}};

static void *ul_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    ul_t *s = drv_alloc(sizeof(ul_t));
    if (!s) DRV_ERR("no memory");
    s->port = hw_uart_open(c, uart_entry(c, m), (uint32_t)drv_num(m, "baud", 0), 1024, 0);
    if (s->port < 0) { free(s); DRV_ERR("UART did not open"); }
    s->tx_sig = drv_signal(c, m, "tx_signal");
    s->tx_every = (int)fmax(100, drv_num(m, "tx_interval_ms", 1000));
    snprintf(s->fmt, sizeof(s->fmt), "%s", drv_str(m, "tx_format", "{v}\\n"));
    s->hex = drv_bool(m, "hex", false);   /* show binary data as hex */
    s->last_tx = NAN;
    return s;
}

static void ul_stop(void *st)
{
    ul_t *s = st;
    hw_uart_close(s->port);
    free(s);
}

static void ul_push(ul_t *s)
{
    s->line[s->len] = 0;
    snprintf(s->ring[s->head], UL_LEN, "%s", s->line);
    s->head = (s->head + 1) % UL_LINES;
    if (s->count < UL_LINES) s->count++;
    s->lines++;
    /* the last number in the line becomes "value": "T=23.5C" -> 23.5 */
    for (int i = s->len - 1; i >= 0; i--) {
        if (isdigit((unsigned char)s->line[i])) {
            int j = i;
            while (j > 0 && (isdigit((unsigned char)s->line[j - 1]) || s->line[j - 1] == '.')) j--;
            if (j > 0 && s->line[j - 1] == '-') j--;
            s->value = (float)atof(s->line + j);
            break;
        }
    }
    s->len = 0;
}

/* "{v}" -> value, "\n" "\r" escapes */
static int ul_format(const char *fmt, float v, char *out, int max)
{
    int o = 0;
    for (const char *p = fmt; *p && o < max - 16; p++) {
        if (p[0] == '{' && p[1] == 'v' && p[2] == '}') { o += snprintf(out + o, (size_t)(max - o), "%g", v); p += 2; }
        else if (p[0] == '\\' && p[1] == 'n') { out[o++] = '\n'; p++; }
        else if (p[0] == '\\' && p[1] == 'r') { out[o++] = '\r'; p++; }
        else out[o++] = *p;
    }
    return o;
}

static void ul_tick(void *st, uint32_t dt)
{
    ul_t *s = st;
    uint8_t b[64];
    int n;
    while ((n = uart_read_bytes(s->port, b, sizeof(b), 0)) > 0) {
        s->rx_bytes += (uint32_t)n;
        for (int i = 0; i < n; i++) {
            if (s->hex) {
                if (s->len + 3 >= UL_LEN) ul_push(s);
                s->len += snprintf(s->line + s->len, (size_t)(UL_LEN - s->len), "%02X ", b[i]);
            } else if (b[i] == '\n' || b[i] == '\r') {
                if (s->len) ul_push(s);
            } else if (s->len < UL_LEN - 1) {
                s->line[s->len++] = isprint(b[i]) ? (char)b[i] : '.';
            } else {
                ul_push(s);
            }
        }
    }
    if (s->hex && s->len) ul_push(s);
    if (s->tx_sig >= 0 && (s->tx_ms += (int)dt) >= s->tx_every) {
        s->tx_ms = 0;
        char o[64];
        float v = sig_value(s->tx_sig);
        int k = ul_format(s->fmt, v, o, sizeof(o));
        uart_write_bytes(s->port, o, (size_t)k);
        s->last_tx = v;
    }
}

static float ul_out(void *st, int i)
{
    ul_t *s = st;
    return i == 0 ? s->value : i == 1 ? (float)s->lines : (float)s->rx_bytes;
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

static const char *ul_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    ul_t *s = st;
    cJSON *t = cJSON_GetObjectItem(args, "text");
    if (!strcmp(action, "send") && cJSON_IsString(t)) {
        char o[256];
        int k = ul_format(t->valuestring, 0, o, sizeof(o));
        uart_write_bytes(s->port, o, (size_t)k);
        return NULL;
    }
    if (!strcmp(action, "send_hex") && cJSON_IsString(t)) {
        uint8_t o[128];
        int k = 0;
        for (const char *p = t->valuestring; *p && k < (int)sizeof(o);) {
            if (hexv(p[0]) >= 0 && hexv(p[1]) >= 0) { o[k++] = (uint8_t)(hexv(p[0]) * 16 + hexv(p[1])); p += 2; }
            else p++;
        }
        uart_write_bytes(s->port, o, (size_t)k);
        return NULL;
    }
    if (!strcmp(action, "clear")) { s->count = s->head = 0; return NULL; }
    return "uart_link: send {text} / send_hex {text} / clear";
}

static void ul_info(void *st, cJSON *o)
{
    ul_t *s = st;
    cJSON *a = cJSON_AddArrayToObject(o, "lines");
    for (int i = 0; i < s->count; i++) {
        int k = (s->head - s->count + i + UL_LINES) % UL_LINES;
        cJSON_AddItemToArray(a, cJSON_CreateString(s->ring[k]));
    }
}

const mod_drv_t DRV_UART_LINK = {.type = "uart_link", .outs = UL_OUTS, .check = need_uart, .start = ul_start, .stop = ul_stop, .tick = ul_tick, .out = ul_out, .cmd = ul_cmd, .info = ul_info};

/* ================================================================== Modbus RTU master */

typedef struct {
    int port, slave, func, start, count, every, timeout, phase_ms, wait_ms, wsig, wreg;
    float scale, regs[8], last_w;
    bool waiting, ok, is_signed;
    uint8_t rx[64];
    int rxn, want;
    uint32_t errors, good;
    int pend_reg;
    int32_t pend_val;
    bool pend;
} mb_t;

static const drv_out_t MB_OUTS[] = {{"r0", 1}, {"r1", 1}, {"r2", 1}, {"r3", 1}, {"r4", 1}, {"r5", 1}, {"r6", 1}, {"r7", 1},
                                    {"ok", 0}, {"errors", 1}, {NULL, 0}};

static uint16_t mb_crc(const uint8_t *d, int n)
{
    uint16_t c = 0xFFFF;
    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xA001 : c >> 1;
    }
    return c;
}

static void mb_send(mb_t *s, const uint8_t *req, int n)
{
    uint8_t b[16];
    memcpy(b, req, (size_t)n);
    uint16_t c = mb_crc(b, n);
    b[n] = (uint8_t)(c & 0xFF);
    b[n + 1] = (uint8_t)(c >> 8);
    uart_flush_input(s->port);
    uart_write_bytes(s->port, b, (size_t)n + 2);
    s->rxn = 0;
    s->wait_ms = 0;
    s->waiting = true;
}

static void *mb_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    mb_t *s = drv_alloc(sizeof(mb_t));
    if (!s) DRV_ERR("no memory");
    s->port = hw_uart_open(c, uart_entry(c, m), (uint32_t)drv_num(m, "baud", 0), 512, 0);
    if (s->port < 0) { free(s); DRV_ERR("UART did not open"); }
    s->slave = (int)fmin(247, fmax(1, drv_num(m, "slave", 1)));
    s->func = (int)drv_num(m, "func", 3);
    if (s->func != 1 && s->func != 2 && s->func != 3 && s->func != 4) s->func = 3;
    s->start = (int)fmax(0, drv_num(m, "start", 0));
    s->count = (int)fmin(8, fmax(1, drv_num(m, "count", 1)));
    s->every = (int)fmax(100, drv_num(m, "interval_ms", 1000));
    s->timeout = (int)fmax(50, drv_num(m, "timeout_ms", 300));
    s->scale = (float)drv_num(m, "scale", 1);
    s->is_signed = drv_bool(m, "signed", false);
    s->wsig = drv_signal(c, m, "write_signal");
    s->wreg = (int)drv_num(m, "write_reg", 0);
    s->last_w = NAN;
    s->phase_ms = s->every;
    return s;
}

static void mb_stop(void *st)
{
    mb_t *s = st;
    hw_uart_close(s->port);
    free(s);
}

static void mb_tick(void *st, uint32_t dt)
{
    mb_t *s = st;
    s->phase_ms += (int)dt;
    if (s->waiting) {
        int n = uart_read_bytes(s->port, s->rx + s->rxn, sizeof(s->rx) - (size_t)s->rxn, 0);
        if (n > 0) s->rxn += n;
        s->wait_ms += (int)dt;
        if (s->rxn >= 5 && (s->rx[1] & 0x80)) s->want = 5;   /* exception reply */
        if (s->rxn >= s->want || s->wait_ms >= s->timeout) {
            s->waiting = false;
            bool good = s->rxn >= s->want && s->rx[0] == s->slave && mb_crc(s->rx, s->want - 2) == (s->rx[s->want - 2] | s->rx[s->want - 1] << 8)
                     && !(s->rx[1] & 0x80);
            if (good && (s->rx[1] == 3 || s->rx[1] == 4)) {
                for (int i = 0; i < s->count; i++) {
                    uint16_t r = (uint16_t)(s->rx[3 + i * 2] << 8 | s->rx[4 + i * 2]);
                    s->regs[i] = (s->is_signed ? (float)(int16_t)r : (float)r) * s->scale;
                }
            } else if (good && (s->rx[1] == 1 || s->rx[1] == 2)) {
                for (int i = 0; i < s->count; i++) s->regs[i] = (s->rx[3 + i / 8] >> (i % 8)) & 1;
            }
            if (good) s->good++; else s->errors++;
            s->ok = good;
        }
        return;
    }
    /* a write waiting? (from the signal or the app) */
    if (s->wsig >= 0) {
        float v = sig_value(s->wsig);
        if (v != s->last_w) { s->last_w = v; s->pend = true; s->pend_reg = s->wreg; s->pend_val = (int32_t)lroundf(v / (s->scale ? s->scale : 1)); }
    }
    if (s->pend) {
        s->pend = false;
        uint8_t q[6] = {(uint8_t)s->slave, 6, (uint8_t)(s->pend_reg >> 8), (uint8_t)s->pend_reg,
                        (uint8_t)(s->pend_val >> 8), (uint8_t)s->pend_val};
        s->want = 8;
        mb_send(s, q, 6);
        return;
    }
    if (s->phase_ms < s->every) return;
    s->phase_ms = 0;
    uint8_t q[6] = {(uint8_t)s->slave, (uint8_t)s->func, (uint8_t)(s->start >> 8), (uint8_t)s->start, 0, (uint8_t)s->count};
    s->want = s->func <= 2 ? 3 + (s->count + 7) / 8 + 2 : 3 + s->count * 2 + 2;
    mb_send(s, q, 6);
}

static float mb_out(void *st, int i)
{
    mb_t *s = st;
    if (i < 8) return s->regs[i];
    return i == 8 ? s->ok : (float)s->errors;
}

static const char *mb_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    mb_t *s = st;
    cJSON *r = cJSON_GetObjectItem(args, "reg"), *v = cJSON_GetObjectItem(args, "value");
    if (!strcmp(action, "write") && cJSON_IsNumber(r) && cJSON_IsNumber(v)) {
        s->pend_reg = r->valueint;
        s->pend_val = v->valueint;
        s->pend = true;
        return NULL;
    }
    if (!strcmp(action, "read")) { s->phase_ms = s->every; return NULL; }
    return "modbus: write {reg, value} / read";
}

static void mb_info(void *st, cJSON *o)
{
    mb_t *s = st;
    cJSON_AddNumberToObject(o, "good", s->good);
    cJSON_AddNumberToObject(o, "errors", s->errors);
    if (!s->ok && s->errors) cJSON_AddStringToObject(o, "error", "нет ответа: адрес, скорость, A/B, DE/RE (RTS)");
}

const mod_drv_t DRV_MODBUS = {.type = "modbus", .outs = MB_OUTS, .check = need_uart, .start = mb_start, .stop = mb_stop, .tick = mb_tick, .out = mb_out, .cmd = mb_cmd, .info = mb_info};

/* ================================================================== IR remote (NEC) */

typedef struct {
    rmt_channel_handle_t rx, tx;
    rmt_encoder_handle_t enc;
    rmt_symbol_word_t *buf;
    volatile size_t got;
    int rx_g, tx_g, send_sig, recv_t;
    uint32_t code, count, send_code;
    bool last_in, repeat;
} ir_t;

static const drv_out_t IR_OUTS[] = {{"code", 1}, {"command", 1}, {"address", 1}, {"received", 0}, {"count", 1}, {NULL, 0}};
#define IR_SYMS 64

static const char *ir_check(const cfg_t *c, const mod_cfg_t *m)
{
    if (drv_gpio(m, "rx") < 0 && drv_gpio(m, "tx") < 0) return "choose the receiver and/or the IR LED pin";
    const char *e = drv_check_gpio(m, "rx", false, false, false, false);
    return e ? e : drv_check_gpio(m, "tx", false, true, false, false);
}

static int ir_gpios(const mod_cfg_t *m, int *o, int max)
{
    int n = drv_add_gpio(o, 0, max, drv_gpio(m, "rx"));
    return drv_add_gpio(o, n, max, drv_gpio(m, "tx"));
}

static bool ir_done(rmt_channel_handle_t ch, const rmt_rx_done_event_data_t *e, void *arg)
{
    ir_t *s = arg;
    s->got = e->num_symbols;
    return false;
}

static const rmt_receive_config_t IR_RCFG = {.signal_range_min_ns = 1250, .signal_range_max_ns = 12000000};

static bool near(uint32_t v, uint32_t want) { return v > want * 7 / 10 && v < want * 13 / 10; }

static void *ir_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    ir_t *s = drv_alloc(sizeof(ir_t));
    if (!s) DRV_ERR("no memory");
    s->rx_g = drv_gpio(m, "rx");
    s->tx_g = drv_gpio(m, "tx");
    s->send_sig = drv_signal(c, m, "send_signal");
    s->send_code = (uint32_t)strtoul(drv_str(m, "send_code", "0x00FF"), NULL, 0);
    if (s->rx_g > 0) {
        s->buf = heap_caps_malloc(IR_SYMS * sizeof(rmt_symbol_word_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        rmt_rx_channel_config_t rc = {.gpio_num = s->rx_g, .clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 1000000, .mem_block_symbols = 64};
        if (!s->buf || rmt_new_rx_channel(&rc, &s->rx) != ESP_OK) { free(s->buf); free(s); DRV_ERR("no free RMT channel for the receiver"); }
        rmt_rx_event_callbacks_t cb = {.on_recv_done = ir_done};
        rmt_rx_register_event_callbacks(s->rx, &cb, s);
        rmt_enable(s->rx);
        rmt_receive(s->rx, s->buf, IR_SYMS * sizeof(rmt_symbol_word_t), &IR_RCFG);
    }
    if (s->tx_g > 0) {
        rmt_tx_channel_config_t tc = {.gpio_num = s->tx_g, .clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 1000000,
                                      .mem_block_symbols = 64, .trans_queue_depth = 2};
        if (rmt_new_tx_channel(&tc, &s->tx) == ESP_OK) {
            rmt_carrier_config_t cc = {.frequency_hz = 38000, .duty_cycle = 0.33f};
            rmt_apply_carrier(s->tx, &cc);
            rmt_copy_encoder_config_t ec = {};
            rmt_new_copy_encoder(&ec, &s->enc);
            rmt_enable(s->tx);
        } else {
            s->tx = NULL;
            snprintf(err, errlen, "no free RMT channel for the IR LED");
        }
    }
    return s;
}

static void ir_stop(void *st)
{
    ir_t *s = st;
    if (s->rx) { rmt_disable(s->rx); rmt_del_channel(s->rx); }
    if (s->tx) { rmt_disable(s->tx); rmt_del_channel(s->tx); rmt_del_encoder(s->enc); }
    free(s->buf);
    free(s);
}

static void ir_send(ir_t *s, uint32_t code)
{
    if (!s->tx) return;
    uint8_t addr = (uint8_t)(code >> 8), cmd = (uint8_t)code;
    uint32_t frame = addr | (uint32_t)(uint8_t)~addr << 8 | (uint32_t)cmd << 16 | (uint32_t)(uint8_t)~cmd << 24;
    static rmt_symbol_word_t sym[34];
    sym[0] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 9000, .level1 = 0, .duration1 = 4500};
    for (int i = 0; i < 32; i++) {
        bool one = (frame >> i) & 1;
        sym[1 + i] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 560, .level1 = 0, .duration1 = one ? 1690 : 560};
    }
    sym[33] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 560, .level1 = 0, .duration1 = 100};
    rmt_transmit_config_t tc = {.loop_count = 0};
    rmt_transmit(s->tx, s->enc, sym, sizeof(sym), &tc);
}

static void ir_tick(void *st, uint32_t dt)
{
    ir_t *s = st;
    s->recv_t = s->recv_t > (int)dt ? s->recv_t - (int)dt : 0;
    if (s->rx && s->got) {
        size_t n = s->got;
        s->got = 0;
        rmt_symbol_word_t *b = s->buf;
        if (n >= 2 && near(b[0].duration0, 9000) && near(b[0].duration1, 2250)) {   /* repeat */
            s->recv_t = 200;
            s->repeat = true;
        } else if (n >= 33 && near(b[0].duration0, 9000) && near(b[0].duration1, 4500)) {
            uint32_t f = 0;
            bool ok = true;
            for (int i = 0; i < 32; i++) {
                uint32_t sp = b[1 + i].duration1;
                if (near(sp, 1690)) f |= 1u << i;
                else if (!near(sp, 560)) { ok = false; break; }
            }
            if (ok) {
                uint8_t addr = (uint8_t)f, cmd = (uint8_t)(f >> 16);
                s->code = (uint32_t)addr << 8 | cmd;
                s->count++;
                s->recv_t = 200;
                s->repeat = false;
            }
        }
        rmt_receive(s->rx, s->buf, IR_SYMS * sizeof(rmt_symbol_word_t), &IR_RCFG);
    }
    if (s->send_sig >= 0) {
        bool in = sig_on(s->send_sig);
        if (in && !s->last_in) ir_send(s, s->send_code);
        s->last_in = in;
    }
}

static float ir_out(void *st, int i)
{
    ir_t *s = st;
    switch (i) {
    case 0: return (float)s->code;
    case 1: return (float)(s->code & 0xFF);
    case 2: return (float)(s->code >> 8);
    case 3: return s->recv_t > 0;
    default: return (float)s->count;
    }
}

static const char *ir_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    ir_t *s = st;
    if (strcmp(action, "send")) return "ir: send {code} or {address, command}";
    if (!s->tx) return "no IR LED pin";
    cJSON *code = cJSON_GetObjectItem(args, "code"), *a = cJSON_GetObjectItem(args, "address"), *c = cJSON_GetObjectItem(args, "command");
    uint32_t v;
    if (cJSON_IsString(code)) v = (uint32_t)strtoul(code->valuestring, NULL, 0);
    else if (cJSON_IsNumber(code)) v = (uint32_t)code->valuedouble;
    else if (cJSON_IsNumber(c)) v = (uint32_t)(cJSON_IsNumber(a) ? a->valueint : 0) << 8 | (uint32_t)(c->valueint & 0xFF);
    else return "code or command required";
    ir_send(s, v);
    return NULL;
}

static void ir_info(void *st, cJSON *o)
{
    ir_t *s = st;
    char b[12];
    snprintf(b, sizeof(b), "0x%04lX", (unsigned long)s->code);
    cJSON_AddStringToObject(o, "last", b);
    cJSON_AddBoolToObject(o, "repeat", s->repeat);
}

const mod_drv_t DRV_IR = {.type = "ir", .outs = IR_OUTS, .check = ir_check, .gpios = ir_gpios, .start = ir_start, .stop = ir_stop, .tick = ir_tick, .out = ir_out, .cmd = ir_cmd, .info = ir_info};

/* ================================================================== I2C scanner */

typedef struct { uint8_t found[32]; int n; } scan_t;

static const drv_out_t SCAN_OUTS[] = {{"count", 1}, {NULL, 0}};

static const char *scan_check(const cfg_t *c, const mod_cfg_t *m)
{
    for (int i = 0; i < c->npins; i++) if (c->pins[i].type == PIN_I2C) return NULL;
    return "add an I2C pin entry (SDA + SCL) first";
}

static const char *known(uint8_t a)
{
    switch (a) {
    case 0x3C: case 0x3D: return "экран SSD1306 / SH1106";
    case 0x76: case 0x77: return "BME280 / BMP280 / BMP180";
    case 0x38: return "AHT10 / AHT20";
    case 0x44: case 0x45: return "SHT3x";
    case 0x40: return "INA219 / PCA9685 / HTU21D";
    case 0x41: case 0x42: case 0x43: return "INA219 / PCA9685";
    case 0x23: case 0x5C: return "BH1750 освещённость";
    case 0x27: case 0x3F: return "LCD 1602 / PCF8574";
    case 0x20: case 0x21: case 0x22: case 0x24: case 0x25: case 0x26: return "PCF8574 / MCP23017 расширитель";
    case 0x48: case 0x49: case 0x4A: case 0x4B: return "ADS1115 АЦП";
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: return "EEPROM 24Cxx";
    case 0x68: return "DS3231 часы / MPU6050";
    case 0x69: return "MPU6050";
    case 0x29: return "VL53L0X / TCS34725";
    case 0x5A: return "MLX90614 / CCS811";
    case 0x60: return "Si5351 / MPL3115";
    case 0x1E: return "HMC5883 компас";
    case 0x0D: return "QMC5883 компас";
    case 0x39: return "APDS9960 / TSL2561";
    default: return "";
    }
}

static void *scan_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    scan_t *s = drv_alloc(sizeof(scan_t));
    if (!s) DRV_ERR("no memory");
    s->n = hw_i2c_scan(s->found, 32);
    return s;
}

static void scan_stop(void *st) { free(st); }
static float scan_out(void *st, int i) { return (float)((scan_t *)st)->n; }

static void scan_info(void *st, cJSON *o)
{
    scan_t *s = st;
    cJSON *a = cJSON_AddArrayToObject(o, "found");
    for (int i = 0; i < s->n; i++) {
        char b[64];
        const char *k = known(s->found[i]);
        snprintf(b, sizeof(b), "0x%02X%s%s", s->found[i], k[0] ? " — " : "", k);
        cJSON_AddItemToArray(a, cJSON_CreateString(b));
    }
}

static const char *scan_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    scan_t *s = st;
    if (strcmp(action, "scan")) return "i2c_scan: scan";
    s->n = hw_i2c_scan(s->found, 32);
    *reply = cJSON_CreateObject();
    scan_info(s, *reply);
    return NULL;
}

const mod_drv_t DRV_I2C_SCAN = {.type = "i2c_scan", .outs = SCAN_OUTS, .check = scan_check, .start = scan_start, .stop = scan_stop, .out = scan_out, .cmd = scan_cmd, .info = scan_info};

/* ================================================================== DMX512 output */

#define DMX_MAX 512
typedef struct {
    int port, nch, every, phase_ms, first;
    int sig[32], nsig;
    bool percent;
    int16_t manual[DMX_MAX];
    uint8_t frame[DMX_MAX + 1];
    uint32_t frames;
} dmx_t;

static const drv_out_t DMX_OUTS[] = {{"frames", 1}, {NULL, 0}};

static void *dmx_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    dmx_t *s = drv_alloc(sizeof(dmx_t));
    if (!s) DRV_ERR("no memory");
    s->port = hw_uart_open(c, uart_entry(c, m), 250000, 256, 1024);
    if (s->port < 0) { free(s); DRV_ERR("UART did not open"); }
    uart_set_stop_bits(s->port, UART_STOP_BITS_2);
    uart_set_parity(s->port, UART_PARITY_DISABLE);
    s->nch = (int)fmin(DMX_MAX, fmax(1, drv_num(m, "channels", 16)));
    s->every = (int)fmax(25, drv_num(m, "refresh_ms", 30));
    s->first = (int)fmax(1, drv_num(m, "first", 1));
    s->percent = drv_bool(m, "percent", false);
    cJSON *in = cJSON_GetObjectItem(m->p, "inputs"), *it;
    cJSON_ArrayForEach(it, in) {
        if (s->nsig >= 32 || !cJSON_IsString(it)) continue;
        int k = -1;
        for (int i = 0; i < c->nsignals; i++) if (!strcmp(c->signals[i].id, it->valuestring)) k = i;
        s->sig[s->nsig++] = k;
    }
    for (int i = 0; i < DMX_MAX; i++) s->manual[i] = -1;
    return s;
}

static void dmx_stop(void *st)
{
    dmx_t *s = st;
    hw_uart_close(s->port);
    free(s);
}

static void dmx_tick(void *st, uint32_t dt)
{
    dmx_t *s = st;
    if ((s->phase_ms += (int)dt) < s->every) return;
    s->phase_ms = 0;
    s->frame[0] = 0;   /* start code */
    for (int ch = 1; ch <= s->nch; ch++) {
        int v = 0;
        int k = ch - s->first;
        if (s->manual[ch - 1] >= 0) v = s->manual[ch - 1];
        else if (k >= 0 && k < s->nsig && s->sig[k] >= 0) {
            float x = sig_value(s->sig[k]);
            v = (int)lroundf(s->percent ? x * 2.55f : x);
        }
        s->frame[ch] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    /* frame, then BREAK (25 bits = 100 us) + idle: the next frame's break-before */
    uart_write_bytes_with_break(s->port, s->frame, (size_t)s->nch + 1, 25);
    s->frames++;
}

static float dmx_out(void *st, int i) { return (float)((dmx_t *)st)->frames; }

static const char *dmx_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    dmx_t *s = st;
    cJSON *ch = cJSON_GetObjectItem(args, "ch"), *v = cJSON_GetObjectItem(args, "value");
    if (!strcmp(action, "set") && cJSON_IsNumber(ch) && ch->valueint >= 1 && ch->valueint <= DMX_MAX) {
        s->manual[ch->valueint - 1] = (int16_t)(cJSON_IsNumber(v) ? fmin(255, fmax(-1, v->valuedouble)) : -1);
        return NULL;
    }
    if (!strcmp(action, "release")) { for (int i = 0; i < DMX_MAX; i++) s->manual[i] = -1; return NULL; }
    return "dmx: set {ch, value (-1 = from the signal)} / release";
}

const mod_drv_t DRV_DMX = {.type = "dmx", .outs = DMX_OUTS, .check = need_uart, .start = dmx_start, .stop = dmx_stop, .tick = dmx_tick, .out = dmx_out, .cmd = dmx_cmd};
