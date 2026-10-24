/*
 * Bus: boards share signals over a CAN (TWAI) bus. The rule is simple:
 * the same signal ID means the same signal on every board of the bus.
 *
 *   master - owns the values. Sends STATE when a signal changes, and repeats
 *            every signal in turn (a panel that was off catches up).
 *   panel  - mirrors the master. A local change (button, encoder, the app)
 *            goes to the master as WRITE; the master applies it and answers
 *            with STATE, so every panel shows the same.
 *
 * Only manual signals are synced (they are the ones that can be set): a list
 * in "signals", or all manual signals when the list is empty.
 *
 * Frame: 11-bit ID = type << 7 | node, data = [hash16 of signal id][float].
 *
 * Wiring:
 *   transceiver - TX/RX to a CAN transceiver (SN65HVD230 / isolated ISO1050...),
 *                 CANH/CANL twisted pair, 120 Ω at both ends of the line.
 *   direct      - desk test without transceivers: TX and RX of every board on
 *                 one wire, 2.2 kΩ from it to 3.3 V, common GND. TX is open drain.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "soc/soc_caps.h"
#if SOC_TWAI_SUPPORTED
#include "driver/twai.h"
#include "esp_private/gpio.h"
#endif
#include "mod_drv.h"
#include "sig.h"

static const char *TAG = "bus";

enum { T_STATE = 1, T_WRITE = 2, T_HELLO = 3 };
#define MAX_NODES 16

typedef struct {
    bool master, direct;
    int tx, rx, node;
    int n;                              /* synced signals */
    uint8_t idx[CFG_MAX_SIGNALS];       /* signal index */
    uint16_t hash[CFG_MAX_SIGNALS];
    float prev[CFG_MAX_SIGNALS];        /* last local value seen */
    float known[CFG_MAX_SIGNALS];       /* last value from / to the master */
    int rr, rr_ms, hello_ms;
    int64_t seen_us[MAX_NODES];         /* last frame from each node */
    int64_t master_us;
    bool running, recovering;
    uint32_t sent, recv, dropped;
    int nodes;
} bus_t;

static const drv_out_t BUS_OUTS[] = {{"online", 0}, {"nodes", 1}, {"errors", 1}, {NULL, 0}};
static bool s_used;   /* one bus per board (one TWAI controller in use) */

static uint16_t hash16(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return (uint16_t)(h ^ (h >> 16));
}

static const char *bus_check(const cfg_t *c, const mod_cfg_t *m)
{
#if !SOC_TWAI_SUPPORTED
    return "bus: this chip has no CAN (TWAI) controller";
#endif
    const char *e = drv_check_gpio(m, "tx", true, true, false, false);
    if (!e) e = drv_check_gpio(m, "rx", true, false, false, false);
    if (e) return e;
    if (drv_gpio(m, "tx") == drv_gpio(m, "rx")) return "TX and RX: two different pins (tie them together on the wire)";
    const char *role = drv_str(m, "role", "panel");
    if (strcmp(role, "master") && strcmp(role, "panel")) return "role: master or panel";
    int node = (int)drv_num(m, "node", 1);
    if (node < 0 || node >= MAX_NODES) return "node: 0-15, different on every board";
    for (int i = 0; i < c->nmods; i++) {
        const mod_cfg_t *o = &c->mods[i];
        if (o != m && o->drv && !strcmp(o->drv->type, "bus")) return "one bus module per board";
    }
    return NULL;
}

static int bus_gpios(const mod_cfg_t *m, int *o, int max)
{
    int n = drv_add_gpio(o, 0, max, drv_gpio(m, "tx"));
    return drv_add_gpio(o, n, max, drv_gpio(m, "rx"));
}

#if SOC_TWAI_SUPPORTED

static void send(bus_t *s, int type, uint16_t h, float v)
{
    twai_message_t f = {.identifier = (uint32_t)(type << 7 | s->node), .data_length_code = type == T_HELLO ? 2 : 6};
    if (type == T_HELLO) {
        f.data[0] = !s->master && s->master_us == 0;   /* 1 = "I need everything" */
        f.data[1] = s->master;                         /* 1 = "I am the main board" */
    } else {
        f.data[0] = (uint8_t)h;
        f.data[1] = (uint8_t)(h >> 8);
        memcpy(&f.data[2], &v, 4);
    }
    if (twai_transmit(&f, 0) == ESP_OK) s->sent++;
    else s->dropped++;
}

static void *bus_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    if (s_used) DRV_ERR("one bus module per board");
    bus_t *s = drv_alloc(sizeof(bus_t));
    if (!s) DRV_ERR("no memory");
    s->master = !strcmp(drv_str(m, "role", "panel"), "master");
    s->direct = !strcmp(drv_str(m, "mode", "direct"), "direct");
    s->tx = drv_gpio(m, "tx");
    s->rx = drv_gpio(m, "rx");
    s->node = (int)drv_num(m, "node", s->master ? 0 : 1);

    /* signals: the list, or every manual signal */
    cJSON *list = cJSON_GetObjectItem(m->p, "signals"), *it;
    for (int i = 0; i < c->nsignals && s->n < CFG_MAX_SIGNALS; i++) {
        const sig_cfg_t *g = &c->signals[i];
        if (g->src != SRC_MANUAL) continue;
        bool want = cJSON_GetArraySize(list) == 0;
        cJSON_ArrayForEach(it, list) if (cJSON_IsString(it) && !strcmp(it->valuestring, g->id)) want = true;
        if (!want) continue;
        s->idx[s->n] = (uint8_t)i;
        s->hash[s->n] = hash16(g->id);
        s->prev[s->n] = s->known[s->n] = sig_value(i);
        s->n++;
    }

    int kbit = (int)drv_num(m, "bitrate", atoi(drv_str(m, "bitrate", "50")));   /* enum (text) or number */
    twai_timing_config_t t;
    switch (kbit) {
    case 25:  t = (twai_timing_config_t)TWAI_TIMING_CONFIG_25KBITS(); break;
    case 100: t = (twai_timing_config_t)TWAI_TIMING_CONFIG_100KBITS(); break;
    case 125: t = (twai_timing_config_t)TWAI_TIMING_CONFIG_125KBITS(); break;
    case 250: t = (twai_timing_config_t)TWAI_TIMING_CONFIG_250KBITS(); break;
    case 500: t = (twai_timing_config_t)TWAI_TIMING_CONFIG_500KBITS(); break;
    default:  t = (twai_timing_config_t)TWAI_TIMING_CONFIG_50KBITS(); kbit = 50; break;
    }
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(s->tx, s->rx, TWAI_MODE_NORMAL);
    g.tx_queue_len = 16;
    g.rx_queue_len = 32;
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK) { free(s); DRV_ERR("CAN controller is busy"); }
    if (s->direct) {
        /* one shared wire: TX only pulls it low, the resistor pulls it up */
        gpio_od_enable(s->tx);
        gpio_pullup_en(s->tx);
        gpio_pullup_en(s->rx);
    }
    twai_start();
    s->running = true;
    s_used = true;
    ESP_LOGI(TAG, "%s node %d, %d kbit/s, %s, %d signals", s->master ? "master" : "panel", s->node, kbit,
             s->direct ? "one wire" : "transceiver", s->n);
    send(s, T_HELLO, 0, 0);
    return s;
}

static void bus_stop(void *st)
{
    bus_t *s = st;
    twai_stop();
    twai_driver_uninstall();
    gpio_reset_pin(s->tx);
    gpio_reset_pin(s->rx);
    s_used = false;
    free(s);
}

static int find(bus_t *s, uint16_t h)
{
    for (int k = 0; k < s->n; k++) if (s->hash[k] == h) return k;
    return -1;
}

static void receive(bus_t *s, const twai_message_t *f, int64_t now)
{
    int type = (int)(f->identifier >> 7), node = (int)(f->identifier & 0x7f);
    if (f->extd || f->rtr || node >= MAX_NODES || node == s->node) return;
    s->recv++;
    s->seen_us[node] = now;
    if (type == T_HELLO) {
        if (s->master && f->data_length_code >= 1 && f->data[0]) s->rr = 0, s->rr_ms = 1000;   /* resend all now */
        if (!s->master && f->data_length_code >= 2 && f->data[1]) s->master_us = now;          /* the main board is here */
        return;
    }
    if (f->data_length_code < 6) return;
    uint16_t h = (uint16_t)(f->data[0] | f->data[1] << 8);
    float v;
    memcpy(&v, &f->data[2], 4);
    int k = find(s, h);
    if (type == T_STATE && !s->master) {
        s->master_us = now;
        if (k < 0) return;
        s->known[k] = v;
        if (sig_value(s->idx[k]) != v) sig_post(s->idx[k], v);
    } else if (type == T_WRITE && s->master && k >= 0) {
        if (sig_value(s->idx[k]) != v) sig_post(s->idx[k], v);
        else send(s, T_STATE, h, v);   /* nothing changes here: still confirm it */
    }
}

static void bus_tick(void *st, uint32_t dt)
{
    bus_t *s = st;
    int64_t now = esp_timer_get_time();

    /* bus off (shorted / alone with errors): recover, then start again */
    twai_status_info_t si;
    if (twai_get_status_info(&si) == ESP_OK) {
        if (si.state == TWAI_STATE_BUS_OFF && !s->recovering) { twai_initiate_recovery(); s->recovering = true; }
        else if (si.state == TWAI_STATE_STOPPED && s->recovering) { twai_start(); s->recovering = false; }
    }

    twai_message_t f;
    for (int i = 0; i < 16 && twai_receive(&f, 0) == ESP_OK; i++) receive(s, &f, now);

    /* local changes */
    for (int k = 0; k < s->n; k++) {
        float v = sig_value(s->idx[k]);
        if (v == s->prev[k]) continue;
        s->prev[k] = v;
        if (s->master) send(s, T_STATE, s->hash[k], v);
        else if (v != s->known[k]) { s->known[k] = v; send(s, T_WRITE, s->hash[k], v); }
    }

    /* master: every signal again, one per 100 ms */
    if (s->master && s->n && (s->rr_ms += (int)dt) >= 100) {
        s->rr_ms = 0;
        s->rr %= s->n;
        send(s, T_STATE, s->hash[s->rr], sig_value(s->idx[s->rr]));
        s->rr++;
    }
    /* everybody: "I am here" every 2 s */
    if ((s->hello_ms += (int)dt) >= 2000) {
        s->hello_ms = 0;
        send(s, T_HELLO, 0, 0);
    }
    if (!s->master && s->master_us && now - s->master_us > 5000000) s->master_us = 0;   /* lost: ask again */

    int n = 0;
    for (int i = 0; i < MAX_NODES; i++) n += s->seen_us[i] && now - s->seen_us[i] < 5000000;
    s->nodes = n;
}

static float bus_out(void *st, int i)
{
    bus_t *s = st;
    if (i == 0) return s->master ? s->nodes > 0 : s->master_us != 0;
    if (i == 1) return (float)s->nodes;
    twai_status_info_t si = {0};
    twai_get_status_info(&si);
    return (float)(si.tx_failed_count + si.bus_error_count);
}

static void bus_info(void *st, cJSON *o)
{
    bus_t *s = st;
    twai_status_info_t si = {0};
    twai_get_status_info(&si);
    static const char *const STATES[] = {"stopped", "running", "bus_off", "recovering"};
    cJSON_AddStringToObject(o, "state", si.state < 4 ? STATES[si.state] : "?");
    cJSON_AddNumberToObject(o, "signals", s->n);
    cJSON_AddNumberToObject(o, "sent", s->sent);
    cJSON_AddNumberToObject(o, "received", s->recv);
    cJSON_AddNumberToObject(o, "dropped", s->dropped);
    cJSON_AddNumberToObject(o, "tx_errors", si.tx_error_counter);
    cJSON_AddNumberToObject(o, "rx_errors", si.rx_error_counter);
}

#else   /* no TWAI */

static void *bus_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen) { DRV_ERR("no CAN controller"); }
static void bus_stop(void *st) { free(st); }
static void bus_tick(void *st, uint32_t dt) {}
static float bus_out(void *st, int i) { return 0; }
static void bus_info(void *st, cJSON *o) {}

#endif

const mod_drv_t DRV_BUS = {.type = "bus", .outs = BUS_OUTS, .check = bus_check, .gpios = bus_gpios, .start = bus_start,
                           .stop = bus_stop, .tick = bus_tick, .out = bus_out, .info = bus_info};
