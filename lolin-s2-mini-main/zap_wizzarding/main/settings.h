#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "zap.h"
#include "inverter.h"
#include "board.h"

#define WIFI_MAX_NETS 5

typedef struct {
    char ssid[33];
    char pass[65];        /* empty = open network */
} wifi_net_t;

/* What the OLED shows (bits of display_cfg_t.items), in this order */
#define DISP_NAME     (1u << 0)
#define DISP_POWER    (1u << 1)    /* voltage + load shedding state */
#define DISP_CONN     (1u << 2)    /* Wi-Fi / USB */
#define DISP_IP       (1u << 3)
#define DISP_TIME     (1u << 4)
#define DISP_CHANNELS (1u << 5)    /* one line per channel */
#define DISP_LOGS     (1u << 6)
#define DISP_INVERTER (1u << 7)    /* PV / load / battery from the inverter (2 lines) */
#define DISP_COUNT    8

/* What wakes the screen up after the timeout */
#define WAKE_CHANNEL  (1u << 0)  /* a channel switched on/off */
#define WAKE_SHED     (1u << 1)  /* load shedding started / ended */

typedef struct {
    uint32_t items;          /* DISP_* */
    uint32_t timeout_s;      /* screen off after this; 0 = always on */
    uint32_t contrast;       /* 0..255 */
    uint32_t log_lines;      /* 1..4 */
    uint32_t wake;           /* WAKE_* */
    int32_t  tz_offset_min;  /* local time = UTC + this (sent by the app) */
} display_cfg_t;

typedef struct settings {
    char name[32];        /* human name shown in the app */
    uint32_t net_count;
    wifi_net_t nets[WIFI_MAX_NETS];   /* saved Wi-Fi networks, the strongest one in range is used */
    zap_ch_cfg_t ch[ZAP_MAX_CH];      /* power channels */
    zap_power_cfg_t power;            /* voltage measurement + load shedding */
    inverter_cfg_t inverter;          /* solar inverter on the COM port */
    inverter_sim_t inv_sim;           /* simulator values set by hand */
    display_cfg_t display;
    oled_cfg_t oled;                  /* OLED pins / address */
    zap_btn_cfg_t btn[ZAP_MAX_BTN];   /* input buttons */
} settings_t;

void settings_init(void);                 /* load from NVS (or defaults) */
settings_t *settings_get(void);           /* in-RAM copy */
void settings_save(void);                 /* write in-RAM copy to NVS */

/* Saved Wi-Fi networks (caller saves with settings_save()). */
int  settings_wifi_find(const char *ssid);            /* index or -1 */
bool settings_wifi_add(const char *ssid, const char *pass);   /* add or update; false if full */
bool settings_wifi_remove(const char *ssid);

const char *device_id(void);

/* Erases all settings of this program (name, program settings, screen); the saved
 * Wi-Fi networks stay if keep_wifi. Takes effect after a reboot. */
void settings_factory_reset(bool keep_wifi);              /* "tor-a1b2c3" from MAC */
