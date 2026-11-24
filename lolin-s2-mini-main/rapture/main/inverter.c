#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "clock.h"
#include "inverter.h"


static const char *TAG = "inverter";

#define UART_PORT  (s_icfg.port_plus1 ? (int)s_icfg.port_plus1 - 1 : UART_NUM_1)
#define BUF_SIZE   512

static SemaphoreHandle_t s_lock;
/* set by the inverter module (mod_inverter.c) */
static inverter_cfg_t s_icfg;
static inverter_sim_t s_isim;
static volatile bool s_changed = true;
static int s_gs[GS_COUNT];
static int s_mode_code = -1;           /* MOD: 0 power on, 1 standby, 2 bypass, 3 battery, 4 fault, 5 hybrid */
static int64_t s_mode_us;
/* other replies: settings (PIRI), faults (FWS), firmware (VFW), energy counter */
static int s_piri[PIRI_COUNT];
static bool s_piri_have;
static int s_fault = -1;
static uint32_t s_warn;
static int64_t s_fws_us;
static int s_fw[3] = {-1, -1, -1};
static int32_t s_energy = -1;          /* ET, kWh */
static int s_flag[INV_FLAGS] = {-1, -1, -1, -1, -1, -1, -1, -1};
static int s_actime[4] = {-1, -1, -1, -1};
/* allowed charging currents (MCHGCR / MUCHGCR), for the info */
static int s_opt_max[16], s_opt_ac[16], s_opt_max_n, s_opt_ac_n;
static double s_pv_wh;                 /* today's solar energy, from the GS power */
static int64_t s_pv_at;
static int s_pv_day = -1;
#define FRESH_US (180 * 1000000LL)     /* FWS / MOD count for 3 minutes */
static int64_t s_updated_us;
static uint32_t s_frames, s_crc_errors, s_bad_frames;
static char s_last_raw[128];

/* line diagnostics (reset when the COM port opens) */
enum { CMD_NONE, CMD_GS, CMD_MOD, CMD_PI, CMD_FWS, CMD_PIRI, CMD_VFW, CMD_FLAG, CMD_ET, CMD_ACCT, CMD_ACLT };
static int s_pending = CMD_NONE;       /* query waiting for its reply (CMD_NONE when listening) */
static uint32_t s_rx_bytes, s_queries, s_no_reply, s_other_proto, s_naks;
static uint32_t s_other_frames;        /* good PI18 replies we do not decode (FWS, PIRI, ED, ...) */
static int s_proto = -1;               /* protocol number the inverter reported (18 = PI18), -1 unknown */
static uint8_t s_last_rx[24];          /* last bytes from the line, whatever they were */
static size_t s_last_rx_len;
static uint8_t s_rx[BUF_SIZE];
static size_t s_rx_len;
static bool s_uart_on;

/* raw frames for the "packet" output: the newest one of each kind ("^Dnnn"), so a GS
 * gets through even when another device asks the inverter many other things */
typedef struct { uint8_t b[INV_PKT_MAX]; uint8_t len; uint32_t seq; } pkt_t;
static pkt_t s_pkt[INV_PKT_KINDS];
static uint32_t s_pkt_seq;             /* number of the newest frame (0 = none) */
static int s_pkt_last = -1;            /* slot of the newest frame */
/* INV_REMOTE: frames waiting for the task (allocated in that mode only: boards without
 * PSRAM are short of RAM) */
static pkt_t *s_rem, *s_rem_work;
static int s_rem_n;
static uint32_t s_rem_done;
static volatile bool s_rem_new;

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
    if (len < 8) return;
    size_t data_len = len - 5 - 3;
    uint16_t want = (uint16_t)(f[len - 3] << 8 | f[len - 2]);
    bool crc_ok = crc_pi(f, len - 3) == want;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (data_len > 10) {   /* keep the last GS (not the short MOD reply) for debugging */
        size_t raw = data_len < sizeof(s_last_raw) - 1 ? data_len : sizeof(s_last_raw) - 1;
        for (size_t i = 0; i < raw; i++) {   /* text for JSON: a broken frame may hold any byte */
            uint8_t ch = f[5 + i];
            s_last_raw[i] = ch >= 0x20 && ch < 0x7F ? (char)ch : '?';
        }
        s_last_raw[raw] = 0;
    }
    if (!crc_ok) {
        s_crc_errors++;
        if (s_icfg.check_crc) {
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
        /* solar energy today: PV power x time between frames (gaps over 2 min do not count) */
        int day = -1;
        if (clock_valid()) {
            time_t t = time(NULL);
            struct tm tm;
            localtime_r(&t, &tm);
            day = tm.tm_yday;
        }
        if (day != s_pv_day) { s_pv_wh = 0; s_pv_day = day; }
        int64_t dt = s_pv_at ? s_updated_us - s_pv_at : 0;
        if (dt > 0 && dt < 120 * 1000000LL) s_pv_wh += (s_gs[GS_PV1_W] + s_gs[GS_PV2_W]) * (dt / 3.6e9);
        s_pv_at = s_updated_us;
        s_frames++;
        if (s_proto < 0) s_proto = 18;   /* a GS reply is PI18 */
        s_pending = CMD_NONE;
    } else if (commas == 0 && dl == 2) {
        /* "^D005NN": the MOD reply (00..06) or the PI reply (protocol number, 18) */
        int v = atoi(data);
        if (s_pending == CMD_PI || (s_pending == CMD_NONE && v > 9)) s_proto = v;
        else { s_mode_code = v; s_mode_us = esp_timer_get_time(); }
        s_frames++;
        s_pending = CMD_NONE;
    } else if (commas >= PIRI_COUNT - 1 && commas <= PIRI_COUNT + 2) {
        /* "^D088...": rated information = the settings (25 or 26 fields) */
        char *p = data;
        for (int i = 0; i < PIRI_COUNT; i++) {
            char *comma = strchr(p, ',');
            if (comma) *comma = 0;
            s_piri[i] = atoi(p);
            p = comma ? comma + 1 : p + strlen(p);
        }
        s_piri_have = true;
        s_frames++;
        s_pending = CMD_NONE;
    } else if (commas == INV_WARNINGS) {
        /* "^D037AA,B,...": fault code + 16 warning flags */
        char *p = data;
        uint32_t w = 0;
        for (int i = 0; i <= INV_WARNINGS; i++) {
            char *comma = strchr(p, ',');
            if (comma) *comma = 0;
            int v = atoi(p);
            if (!i) s_fault = v;
            else if (v) w |= 1u << (i - 1);
            p = comma ? comma + 1 : p + strlen(p);
        }
        s_warn = w;
        s_fws_us = esp_timer_get_time();
        s_frames++;
        s_pending = CMD_NONE;
    } else if (commas == 2 && dl == 17) {
        /* "^D020AAAAA,BBBBB,CCCCC": firmware versions */
        char *p = data;
        for (int i = 0; i < 3; i++) {
            char *comma = strchr(p, ',');
            if (comma) *comma = 0;
            s_fw[i] = atoi(p);
            p = comma ? comma + 1 : p + strlen(p);
        }
        s_frames++;
        s_pending = CMD_NONE;
    } else if (commas == INV_FLAGS && dl == 2 * INV_FLAGS + 1) {
        /* "^D020A,B,C,D,E,F,G,H,I": enable / disable flags (same header as VFW) */
        for (int i = 0; i < INV_FLAGS; i++) s_flag[i] = data[2 * i] - '0';
        s_frames++;
        s_pending = CMD_NONE;
    } else if (commas == 0 && dl == 8) {
        /* "^D011NNNNNNNN": an energy counter. Only ours (ET) is known: a program reading
         * the inverter asks the days of a month (ED) for its chart, and a listener cannot
         * see which day */
        if (s_pending == CMD_ET) s_energy = (int32_t)atol(data);
        s_frames++;
        s_pending = CMD_NONE;
    } else if (commas == 1 && dl == 9) {
        /* "^D012HHMM,HHMM": ACCT or ACLT, told apart only by our own query */
        if (s_pending == CMD_ACCT || s_pending == CMD_ACLT) {
            int k = s_pending == CMD_ACCT ? 0 : 2;
            s_actime[k] = atoi(data);
            s_actime[k + 1] = atoi(data + 5);
        }
        s_frames++;
        s_pending = CMD_NONE;
    } else if (commas >= 3 && dl == (size_t)commas * 4 + 3) {
        /* "^D034010,020,...": allowed charging currents; with 002 it is the AC list */
        int v[16], n = 0;
        for (char *p = data; *p && n < 16; p += 4) v[n++] = atoi(p);
        bool ac = n && v[0] < 10;
        memcpy(ac ? s_opt_ac : s_opt_max, v, sizeof(int) * (size_t)n);
        if (ac) s_opt_ac_n = n; else s_opt_max_n = n;
        s_frames++;
        s_pending = CMD_NONE;
    } else if (crc_ok) {
        s_other_frames++;   /* a good reply to another query (FWS, PIRI, ED...): not ours to decode */
        s_pending = CMD_NONE;
    } else {
        s_bad_frames++;     /* CRC not checked and the shape is unknown */
    }
    xSemaphoreGive(s_lock);
}

static void keep_packet(const uint8_t *f, size_t len)
{
    if (len > INV_PKT_MAX) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* the slot of the same kind ("^Dnnn"), else an empty one, else the oldest */
    int k = -1, old = 0;
    for (int i = 0; i < INV_PKT_KINDS; i++) {
        if (s_pkt[i].len >= 5 && !memcmp(s_pkt[i].b, f, 5)) { k = i; break; }
        if (s_pkt[i].seq < s_pkt[old].seq) old = i;
    }
    if (k < 0) k = old;
    pkt_t *p = &s_pkt[k];
    memcpy(p->b, f, len);
    p->len = (uint8_t)len;
    p->seq = ++s_pkt_seq;
    s_pkt_last = k;
    xSemaphoreGive(s_lock);
}

/* Feeds raw bytes from the COM port (or the simulator) and cuts out frames. */
static void feed(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s_rx_len >= BUF_SIZE) s_rx_len = 0;   /* garbage without frames: start over */
        s_rx[s_rx_len++] = b[i];
        /* a frame ends with CR; LF is taken too (some adapters and capture tools turn
         * CR into LF; the protocol never puts 0x0A into the CRC bytes) */
        if (b[i] != '\r' && b[i] != '\n') continue;
        if (s_rx_len == 1) {   /* the LF of a CR LF pair, or a stray end byte */
            s_rx_len = 0;
            continue;
        }
        /* find the "^D" start whose declared length fits
         * (an earlier "^D" can be a broken reply that lost its own CR) */
        bool seen = false, done = false;
        for (size_t st = 0; st + 5 <= s_rx_len && !done; st++) {
            if (s_rx[st] != '^' || s_rx[st + 1] != 'D') continue;
            seen = true;
            int declared = (s_rx[st + 2] - '0') * 100 + (s_rx[st + 3] - '0') * 10 + (s_rx[st + 4] - '0');
            if (declared >= 3 && (size_t)declared + 5 == s_rx_len - st) {
                keep_packet(s_rx + st, s_rx_len - st);
                handle_frame(s_rx + st, s_rx_len - st);
                done = true;
            }
        }
        if (!done) {
            /* not a PI18 data frame: tell why for the diagnostics */
            bool pi30 = false, nak = false;
            for (size_t st = 0; st + 1 < s_rx_len; st++) {
                if (s_rx[st] == '(') pi30 = true;                              /* PI30: "(230.0 50.0 ..." / "(NAK" */
                if (s_rx[st] == '^' && (s_rx[st + 1] == '0' || s_rx[st + 1] == '1')) nak = true;   /* PI18 ^0 / ^1 */
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (seen) s_bad_frames++;
            else if (pi30) s_other_proto++;
            else if (nak) s_naks++;
            xSemaphoreGive(s_lock);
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
    return s_isim.manual & (1u << k);
}

static double sv(int k, double automatic)
{
    if (!man(k)) return automatic;
    int32_t v = s_isim.v[k];
    return SIM_TENTH[k] ? v / 10.0 : v;
}

/* One GS frame from the daily model; any value set by hand in the app replaces the
 * model, and the values that depend on it follow (battery current from solar
 * minus load, load % from VA, ...). */
static size_t sim_frame(char out[128], int *mod)
{
    const inverter_cfg_t *c = &s_icfg;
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
    if (man(SIM_SOC)) s_sim_soc = s_isim.v[SIM_SOC];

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
    const inverter_sim_t *sim = &s_isim;
    cJSON *j = cJSON_AddObjectToObject(o, "sim");
    for (int k = 0; k < SIM_COUNT; k++) {
        if (!(sim->manual & (1u << k))) cJSON_AddNullToObject(j, SIM_KEYS[k]);
        else if (k == SIM_GRID) cJSON_AddBoolToObject(j, SIM_KEYS[k], sim->v[k] != 0);
        else cJSON_AddNumberToObject(j, SIM_KEYS[k], SIM_TENTH[k] ? sim->v[k] / 10.0 : sim->v[k]);
    }
}

/* "^Dnnn<data><crc><cr>" around any data (out: 128 bytes) */
static size_t sim_wrap(char *out, const char *data)
{
    size_t len = (size_t)snprintf(out, 120, "^D%03u%s", (unsigned)(strlen(data) + 3), data);
    uint16_t c = crc_pi((const uint8_t *)out, len);
    out[len++] = (char)(c >> 8);
    out[len++] = (char)(c & 0xFF);
    out[len++] = '\r';
    return len;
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

static int s_open_port = -1;

static void uart_close(void)
{
    if (s_uart_on) {
        uart_driver_delete(s_open_port);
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
    s_open_port = UART_PORT;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_rx_bytes = s_queries = s_no_reply = s_other_proto = s_naks = s_other_frames = 0;
    s_frames = s_crc_errors = s_bad_frames = 0;
    s_proto = -1;
    s_pending = CMD_NONE;
    s_last_rx_len = 0;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "COM port: TX GPIO%u, RX GPIO%u, 2400 8N1, %s", (unsigned)c->tx_pin, (unsigned)c->rx_pin,
             c->poll ? "polling the inverter" : "listening only");
}

static void inverter_task(void *arg)
{
    int64_t next_query = 0;
    uint32_t q = 0;
    while (1) {
        const inverter_cfg_t *c = &s_icfg;
        if (s_changed) {
            s_changed = false;
            s_rx_len = 0;
            if (c->mode == INV_UART) uart_open(c);
            else uart_close();
            if (c->mode == INV_SIM) ESP_LOGI(TAG, "simulator on (no inverter needed)");
            if (c->mode == INV_REMOTE) ESP_LOGI(TAG, "frames from another board");
            s_rem_done = 0;
            /* another source: nothing of the old one stays (settings, faults, counters) */
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_piri_have = false;
            s_fault = -1;
            s_warn = 0;
            s_fws_us = s_mode_us = s_updated_us = 0;
            s_mode_code = -1;
            s_fw[0] = s_fw[1] = s_fw[2] = -1;
            s_energy = -1;
            for (int i = 0; i < INV_FLAGS; i++) s_flag[i] = -1;
            for (int i = 0; i < 4; i++) s_actime[i] = -1;
            s_opt_max_n = s_opt_ac_n = 0;
            s_pv_at = 0;
            xSemaphoreGive(s_lock);
            if (c->mode == INV_REMOTE && !s_rem) {
                pkt_t *a = calloc(INV_PKT_KINDS, sizeof(pkt_t)), *b = calloc(INV_PKT_KINDS, sizeof(pkt_t));
                if (a && b) {
                    s_rem_work = b;
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    s_rem = a;
                    s_rem_n = 0;
                    xSemaphoreGive(s_lock);
                } else {
                    free(a);
                    free(b);
                    ESP_LOGE(TAG, "no memory for frames from another board");
                }
            }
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
                uint32_t k = q++;
                if (k % 6 == 0) {
                    n = sim_mod_frame(f, mod);
                    feed((const uint8_t *)f, n);
                }
                if (k % 6 == 2) {
                    /* faults / warnings: "line fail" while the simulated grid is off */
                    n = sim_wrap(f, mod == 3 ? "00,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0" : "00,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0");
                    feed((const uint8_t *)f, n);
                }
                if (k % 30 == 4) {   /* settings: a 5 kW 48 V unit like the real one */
                    char d[100];
                    snprintf(d, sizeof(d), "2200,227,2200,500,227,%04u,%04u,480,460,540,420,584,540,1,02,010,0,0,0,9,%u,0,0,0,1,00",
                             (unsigned)(s_icfg.rated_va % 10000), (unsigned)(s_icfg.rated_va % 10000), s_icfg.feed_grid ? 1u : 0u);
                    n = sim_wrap(f, d);
                    feed((const uint8_t *)f, n);
                }
                if (k % 60 == 7) {
                    n = sim_wrap(f, "05210,00000,00000");
                    feed((const uint8_t *)f, n);
                    n = sim_wrap(f, "1,1,0,1,1,1,0,1,2");
                    feed((const uint8_t *)f, n);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        } else if (c->mode == INV_UART && s_uart_on) {
            if (c->poll && now >= next_query) {
                next_query = now + (int64_t)interval * 1000;
                /* PI (protocol id) first and then now and again until the inverter
                 * confirms PI18; MOD every 6th query, GS otherwise */
                /* GS mostly; MOD and FWS every 6th, the settings every 30th, firmware every 60th */
                int cmd = (s_proto != 18 && q % 10 == 0) ? CMD_PI
                        : q % 60 == 13 ? CMD_VFW : q % 60 == 23 ? CMD_ET : q % 60 == 43 ? CMD_FLAG
                        : q % 120 == 33 ? CMD_ACCT : q % 120 == 93 ? CMD_ACLT : q % 30 == 1 ? CMD_PIRI
                        : q % 6 == 3 ? CMD_MOD : q % 6 == 5 ? CMD_FWS : CMD_GS;
                q++;
                static const char *const QN[] = {"", "GS", "MOD", "PI", "FWS", "PIRI", "VFW", "FLAG", "ET", "ACCT", "ACLT"};
                char f[16];
                size_t n = make_query(f, QN[cmd]);
                xSemaphoreTake(s_lock, portMAX_DELAY);
                if (s_pending != CMD_NONE) s_no_reply++;   /* the previous query got no reply */
                s_pending = cmd;
                s_queries++;
                xSemaphoreGive(s_lock);
                s_rx_len = 0;   /* a reply belongs to this query: drop leftovers */
                uart_write_bytes(UART_PORT, f, n);
            }
            uint8_t b[128];
            int n = uart_read_bytes(UART_PORT, b, sizeof(b), pdMS_TO_TICKS(100));
            if (n > 0) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_rx_bytes += (uint32_t)n;
                for (int i = 0; i < n; i++) {   /* keep the last bytes, oldest first */
                    if (s_last_rx_len == sizeof(s_last_rx)) {
                        memmove(s_last_rx, s_last_rx + 1, sizeof(s_last_rx) - 1);
                        s_last_rx_len--;
                    }
                    s_last_rx[s_last_rx_len++] = b[i];
                }
                xSemaphoreGive(s_lock);
                feed(b, (size_t)n);
            }
        } else if (c->mode == INV_REMOTE) {
            if (s_rem_new) {
                pkt_t *f = s_rem_work;
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_rem_new = false;
                int n = s_rem_n;
                memcpy(f, s_rem, sizeof(pkt_t) * (size_t)n);
                xSemaphoreGive(s_lock);
                /* oldest first (the text comes so); feed the frames not fed yet, all of them
                 * when that board restarted and counts from the start again */
                uint32_t newest = 0;
                for (int j = 0; j < n; j++) if (f[j].seq > newest) newest = f[j].seq;
                bool restarted = newest < s_rem_done;
                for (int j = 0; j < n; j++) {
                    if (!restarted && f[j].seq <= s_rem_done) continue;
                    s_rx_len = 0;
                    feed(f[j].b, f[j].len);
                }
                if (newest) s_rem_done = newest;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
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
    const inverter_cfg_t *c = &s_icfg;
    if (c->mode == INV_OFF || !s_updated_us) return false;
    int64_t max_age = (int64_t)(c->interval_ms < 1000 ? 1000 : c->interval_ms) * 3000 + 5000000;
    return esp_timer_get_time() - s_updated_us < max_age;
}

uint32_t inverter_frames(void)
{
    return s_frames;
}

int inverter_get(int field)
{
    return (field >= 0 && field < GS_COUNT) ? s_gs[field] : 0;
}

int inverter_battery_mv(void)
{
    return inverter_valid() ? s_gs[GS_BAT_V] * 100 : -1;
}

int inverter_piri(int field)
{
    return s_piri_have && field >= 0 && field < PIRI_COUNT ? s_piri[field] : -1;
}

static bool fresh(int64_t at)
{
    return at && s_icfg.mode != INV_OFF && esp_timer_get_time() - at < FRESH_US;
}

int inverter_fault(void) { return fresh(s_fws_us) ? s_fault : -1; }
uint32_t inverter_warnings(void) { return fresh(s_fws_us) ? s_warn : 0; }
int inverter_mode(void) { return fresh(s_mode_us) ? s_mode_code : -1; }
int inverter_fw(int cpu) { return cpu >= 0 && cpu < 3 ? s_fw[cpu] : -1; }
int inverter_flag(int i) { return i >= 0 && i < INV_FLAGS ? s_flag[i] : -1; }
int inverter_ac_time(int which) { return which >= 0 && which < 4 ? s_actime[which] : -1; }
float inverter_energy_total(void) { return s_energy < 0 ? -1 : (float)s_energy; }
float inverter_pv_today(void) { return (float)(s_pv_wh / 1000.0); }

static const char *mode_str(uint32_t m)
{
    return m == INV_UART ? "uart" : m == INV_SIM ? "sim" : m == INV_REMOTE ? "remote" : "off";
}

cJSON *inverter_status_json(void)
{
    const inverter_cfg_t *c = &s_icfg;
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
    if (c->mode == INV_UART) {
        /* what is wrong with the line, in one word, plus the numbers behind it */
        const char *st;
        if (ok) st = "ok";
        else if (!c->poll && !s_rx_bytes) st = "waiting";        /* listening: nobody talks yet */
        else if (!s_queries && c->poll) st = "starting";
        else if (!s_rx_bytes) st = "silent";                      /* no byte at all: wiring, TX/RX, power */
        else if (s_other_proto) st = "other_protocol";            /* "(..." replies: a PI30 inverter */
        else if (s_crc_errors && !s_frames) st = "crc";           /* frames, but every CRC is wrong */
        else if (s_naks && !s_frames) st = "nak";                 /* the inverter refuses our queries */
        else if (s_frames) st = "stale";                          /* it answered before, not lately */
        else st = "garbage";                                      /* bytes, but no frames: level converter, baud */
        cJSON *l = cJSON_AddObjectToObject(o, "link");
        cJSON_AddStringToObject(l, "state", st);
        cJSON_AddNumberToObject(l, "protocol", s_proto);
        cJSON_AddNumberToObject(l, "queries", s_queries);
        cJSON_AddNumberToObject(l, "no_reply", s_no_reply);
        cJSON_AddNumberToObject(l, "rx_bytes", s_rx_bytes);
        cJSON_AddNumberToObject(l, "other_protocol", s_other_proto);
        cJSON_AddNumberToObject(l, "nak", s_naks);
        cJSON_AddNumberToObject(l, "other_frames", s_other_frames);
        char hex[sizeof(s_last_rx) * 3 + 1];
        size_t hn = 0;
        for (size_t i = 0; i < s_last_rx_len; i++) hn += (size_t)snprintf(hex + hn, sizeof(hex) - hn, i ? " %02X" : "%02X", s_last_rx[i]);
        hex[hn] = 0;
        cJSON_AddStringToObject(l, "last_rx_hex", hex);
    }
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
        if (fresh(s_fws_us)) {
            cJSON_AddNumberToObject(d, "fault", s_fault);
            cJSON_AddNumberToObject(d, "warnings", s_warn);
        }
        if (s_fw[0] >= 0) cJSON_AddNumberToObject(d, "fw_main", s_fw[0]);
        if (s_energy >= 0) cJSON_AddNumberToObject(d, "energy_total_kwh", s_energy);
        cJSON_AddNumberToObject(d, "pv_today_kwh", round(s_pv_wh) / 1000.0);
        if (s_flag[0] >= 0) {
            cJSON *fl = cJSON_AddArrayToObject(d, "flags");
            for (int i = 0; i < INV_FLAGS; i++) cJSON_AddItemToArray(fl, cJSON_CreateNumber(s_flag[i]));
        }
        if (s_opt_max_n) cJSON_AddItemToObject(d, "max_chg_options", cJSON_CreateIntArray(s_opt_max, s_opt_max_n));
        if (s_opt_ac_n) cJSON_AddItemToObject(d, "ac_chg_options", cJSON_CreateIntArray(s_opt_ac, s_opt_ac_n));
        cJSON_AddBoolToObject(d, "grid_ok", s_gs[GS_GRID_V] > 500);
        cJSON_AddStringToObject(d, "grid_flow", s_gs[GS_LINE_DIR] == 1 ? "import" : s_gs[GS_LINE_DIR] == 2 ? "export" : "none");
    }
    if (s_piri_have) {
        static const char *const pn[PIRI_COUNT] = {
            "in_v", "in_a", "out_v", "out_hz", "out_a", "out_va", "out_w", "bat_v", "recharge_v",
            "redischarge_v", "cutoff_v", "bulk_v", "float_v", "bat_type", "ac_chg_a", "max_chg_a",
            "in_range", "out_prio", "chg_prio", "parallel_max", "grid_tie", "topology", "out_model",
            "solar_prio", "mppt_n",
        };
        static const uint8_t pt[PIRI_COUNT] = {1, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        cJSON *st = cJSON_AddObjectToObject(o, "settings");
        for (int i = 0; i < PIRI_COUNT; i++) cJSON_AddNumberToObject(st, pn[i], pt[i] ? s_piri[i] / 10.0 : s_piri[i]);
    }
    xSemaphoreGive(s_lock);
    return o;
}

/* the module's settings changed */
void inverter_configure(const inverter_cfg_t *c, const inverter_sim_t *sim)
{
    s_icfg = *c;
    if (sim) s_isim = *sim;
    s_changed = true;
    s_sim_kick = true;
}

void inverter_set_sim(const inverter_sim_t *sim)
{
    s_isim = *sim;
    s_sim_kick = true;
}

const inverter_sim_t *inverter_sim(void) { return &s_isim; }
const inverter_cfg_t *inverter_cfg(void) { return &s_icfg; }

cJSON *inverter_sim_json(void)
{
    cJSON *o = cJSON_CreateObject();
    sim_json(o);
    cJSON *j = cJSON_DetachItemFromObject(o, "sim");
    cJSON_Delete(o);
    return j;
}

/* ------------------------------------------------------------------ raw frames */

uint32_t inverter_packet(uint8_t *buf, size_t cap, size_t *len)
{
    *len = 0;
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t seq = s_pkt_seq;
    if (seq && s_pkt_last >= 0) {
        const pkt_t *p = &s_pkt[s_pkt_last];
        *len = p->len <= cap ? p->len : 0;
        memcpy(buf, p->b, *len);
    }
    xSemaphoreGive(s_lock);
    return seq;
}

uint32_t inverter_packet_seq(void)
{
    return s_pkt_seq;
}

size_t inverter_packets_text(char *out, size_t cap)
{
    size_t k = 0;
    out[0] = 0;
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t after = 0;
    for (int c = 0; c < INV_PKT_KINDS; c++) {   /* oldest first */
        int best = -1;
        for (int i = 0; i < INV_PKT_KINDS; i++) {
            if (s_pkt[i].seq > after && (best < 0 || s_pkt[i].seq < s_pkt[best].seq)) best = i;
        }
        if (best < 0) break;
        const pkt_t *p = &s_pkt[best];
        after = p->seq;
        int h = snprintf(out + k, cap - k, "%s%lu:", k ? "," : "", (unsigned long)p->seq);
        size_t olen = 0;
        if (h < 0 || k + (size_t)h >= cap ||
            mbedtls_base64_encode((unsigned char *)out + k + h, cap - k - (size_t)h, &olen, p->b, p->len)) {
            out[k] = 0;
            break;
        }
        k += (size_t)h + olen;
    }
    xSemaphoreGive(s_lock);
    return k;
}

void inverter_remote_text(const char *txt)
{
    if (!s_lock || !txt || !txt[0]) return;
    if (!s_rem || !s_rem_work) return;
    static uint8_t tmp[INV_PKT_MAX];   /* only the module task calls this */
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const char *p = txt;
    while (*p && n < INV_PKT_KINDS) {
        char *end;
        unsigned long seq = strtoul(p, &end, 10);
        if (*end != ':' || !seq) break;
        const char *b = end + 1, *e = strchr(b, ',');
        size_t bl = e ? (size_t)(e - b) : strlen(b), olen = 0;
        if (mbedtls_base64_decode(tmp, sizeof(tmp), &olen, (const unsigned char *)b, bl)) break;
        memcpy(s_rem[n].b, tmp, olen);
        s_rem[n].len = (uint8_t)olen;
        s_rem[n].seq = (uint32_t)seq;
        n++;
        p = e ? e + 1 : b + bl;
    }
    s_rem_n = n;
    s_rem_new = n > 0;
    xSemaphoreGive(s_lock);
}
