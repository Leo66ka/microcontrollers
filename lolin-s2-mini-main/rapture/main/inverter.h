/*
 * Hybrid solar inverter over its COM port (RS232 through a level converter, e.g.
 * MAX3232), protocol PI18 (Voltronic / MPP Solar / Easun 5 kW hybrid):
 *   query     ^P005GS<crc><cr>   -> ^D106<GS fields><crc><cr>   general status
 *   query     ^P005MOD<crc><cr>  -> ^D005<NN><crc><cr>          working mode
 * 2400 baud 8N1. CRC: CRC-16/XMODEM, bytes 0x28 0x0D 0x0A of the CRC bumped by 1.
 *
 * Modes: off / uart (poll the inverter, or only listen to another device polling
 * it) / sim (built-in simulator that produces real frames with CRC, for testing
 * without an inverter).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"

#define INV_OFF  0u
#define INV_UART 1u
#define INV_SIM  2u
#define INV_REMOTE 3u   /* frames come from another board's inverter module (its "packet" output) */

typedef struct {
    uint32_t mode;         /* INV_* */
    uint32_t tx_pin;       /* ESP32 TX -> converter -> inverter RX */
    uint32_t rx_pin;       /* inverter TX -> converter -> ESP32 RX */
    uint32_t poll;         /* 1 = send queries, 0 = listen only */
    uint32_t interval_ms;  /* query period */
    uint32_t check_crc;    /* 1 = drop frames with a bad CRC */
    /* added in fw 0.4 (older NVS blobs are shorter: defaults are kept) */
    uint32_t feed_grid;    /* 1 = hybrid: surplus solar goes to the grid; 0 = off-grid */
    uint32_t rated_va;     /* inverter size, for the load % (5000) */
    uint32_t port_plus1;   /* UART port + 1 from hw.c (0 = UART1) */
} inverter_cfg_t;

/* Simulator: every value is automatic (daily model) unless set by hand.
 * Units as in the GS frame: volts and hertz in 0.1. */
enum {
    SIM_PV_W, SIM_PV_V, SIM_GRID, SIM_OUT_W, SIM_TEMP, SIM_LOAD_PCT, SIM_GRID_V, SIM_GRID_HZ,
    SIM_BAT_V, SIM_CHG_A, SIM_DIS_A, SIM_OUT_V, SIM_OUT_HZ, SIM_OUT_VA, SIM_SOC, SIM_COUNT
};
typedef struct {
    uint32_t manual;       /* bit per SIM_* : value set by hand */
    int32_t  v[SIM_COUNT];
} inverter_sim_t;

/* General status (GS), 28 fields; voltages/frequencies in 0.1 units */
enum {
    GS_GRID_V, GS_GRID_HZ, GS_OUT_V, GS_OUT_HZ, GS_OUT_VA, GS_OUT_W, GS_LOAD_PCT,
    GS_BAT_V, GS_BAT_SCC_V, GS_BAT_SCC2_V, GS_BAT_DIS_A, GS_BAT_CHG_A, GS_BAT_CAP,
    GS_TEMP_INV, GS_TEMP_MPPT1, GS_TEMP_MPPT2, GS_PV1_W, GS_PV2_W, GS_PV1_V, GS_PV2_V,
    GS_CFG_CHANGED, GS_MPPT1_ST, GS_MPPT2_ST, GS_LOAD_ON, GS_BAT_DIR, GS_DCAC_DIR, GS_LINE_DIR,
    GS_PARALLEL_ID, GS_COUNT
};

/* Rated information / settings (PIRI, "^D088"): voltages in 0.1 V, frequency 0.1 Hz,
 * currents 0.1 A (rated) or A (charging) */
enum {
    PIRI_IN_V, PIRI_IN_A, PIRI_OUT_V, PIRI_OUT_HZ, PIRI_OUT_A, PIRI_OUT_VA, PIRI_OUT_W,
    PIRI_BAT_V, PIRI_RECHG_V, PIRI_REDIS_V, PIRI_UNDER_V, PIRI_BULK_V, PIRI_FLOAT_V,
    PIRI_BAT_TYPE,      /* 0 AGM, 1 flooded, 2 user */
    PIRI_AC_CHG_A,      /* max charging current from the grid, A */
    PIRI_MAX_CHG_A,     /* max charging current, A */
    PIRI_IN_RANGE,      /* 0 appliance, 1 UPS */
    PIRI_OUT_PRIO,      /* 0 solar-utility-battery, 1 solar-battery-utility */
    PIRI_CHG_PRIO,      /* 0 solar first, 1 solar and utility, 2 only solar */
    PIRI_PAR_MAX, PIRI_MACHINE /* 0 off-grid, 1 grid-tie */, PIRI_TOPO,
    PIRI_OUT_MODEL,     /* 0 single, 1 parallel, 2..4 phase 1..3 of three */
    PIRI_SOLAR_PRIO,    /* 0 battery-load-utility, 1 load-battery-utility */
    PIRI_MPPT_N, PIRI_COUNT
};
#define INV_WARNINGS 16   /* FWS flags, bit i = flag i (line fail, output short, ...) */

void inverter_start(void);
void inverter_config_changed(void);

bool inverter_valid(void);              /* fresh GS data */
uint32_t inverter_frames(void);        /* packets decoded since the port opened (GS, MOD, PI) */
int  inverter_get(int field);           /* GS_* value, 0 if none */
int  inverter_battery_mv(void);         /* -1 if no fresh data */
int  inverter_piri(int field);          /* PIRI_* value, -1 if no settings frame yet */
int  inverter_fault(void);              /* FWS fault code (0 none), -1 if no fresh FWS */
uint32_t inverter_warnings(void);       /* FWS flags (0 if none fresh) */
int  inverter_mode(void);               /* MOD: 0 power on, 1 standby, 2 bypass, 3 battery, 4 fault,
                                           5 hybrid / line; -1 if none fresh */
int  inverter_fw(int cpu);              /* VFW: 0 main, 1, 2 slaves; -1 none */
/* FLAG ("^D020A,B,...,I"): A buzzer, B overload bypass, C LCD escape after 1 min,
 * D overload restart, E over temperature restart, F backlight, G alarm on primary
 * source interrupt, H fault code record; -1 none */
#define INV_FLAGS 8
int  inverter_flag(int i);
/* AC charging / AC supplies the load time windows (ACCT / ACLT), HHMM; -1 unknown
 * (only when this board polls: a listener cannot tell the two replies apart) */
int  inverter_ac_time(int which);       /* 0 charge from, 1 charge to, 2 load from, 3 load to */
float inverter_energy_total(void);      /* ET, kWh (this board polls), -1 none */
float inverter_pv_today(void);          /* solar energy today, kWh, counted from the PV power */

/* sim values from JSON {"pv_w": 1200, "grid": false, "bat_v": 52.4, "out_w": null (= auto)} */
const char *inverter_sim_from_json(inverter_sim_t *sim, cJSON *values);
void inverter_sim_changed(void);   /* produce the next frame right away */

cJSON *inverter_status_json(void);
void inverter_configure(const inverter_cfg_t *c, const inverter_sim_t *sim);
void inverter_set_sim(const inverter_sim_t *sim);
const inverter_sim_t *inverter_sim(void);
const inverter_cfg_t *inverter_cfg(void);
cJSON *inverter_sim_json(void);   /* {"pv_w": 1200 | null, ...} */

/* Raw PI18 frames, byte for byte as they came ("^D...<crc><cr>", from the COM port, the
 * simulator or another board). Every frame gets the next number (seq, 0 = none yet). */
#define INV_PKT_MAX 128
uint32_t inverter_packet(uint8_t *buf, size_t cap, size_t *len);    /* the last frame */
uint32_t inverter_packet_seq(void);
/* To hand frames on: the newest frame of each kind ("^Dnnn" header, up to INV_PKT_KINDS),
 * oldest first, as text "seq:base64,seq:base64,..." ("" when none) */
#define INV_PKT_KINDS 4
#define INV_PKT_TEXT_MAX (INV_PKT_KINDS * (12 + (INV_PKT_MAX + 2) / 3 * 4) + 1)
size_t inverter_packets_text(char *out, size_t cap);
/* INV_REMOTE: that text from another board; frames not fed yet are decoded here */
void inverter_remote_text(const char *txt);
