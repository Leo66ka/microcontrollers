/*
 * Small settings in NVS (namespace "tor", same keys as pump_controller and
 * zap_wizzarding, so the name and Wi-Fi survive a switch to this firmware).
 * The board's job (pins, signals, LEDs, modules) lives in the config store (cfg.h).
 */
#pragma once

#define WAKE_ANY    1
#define WAKE_SWITCH 2
#include <stdbool.h>
#include <stdint.h>

#define WIFI_MAX_NETS 5

typedef struct {
    char ssid[33];
    char pass[65];        /* empty = open network */
} wifi_net_t;

/* OLED screen: what it shows and when it sleeps */
#define DISP_NAME     (1u << 0)
#define DISP_CONN     (1u << 1)    /* Wi-Fi signal / internet / USB */
#define DISP_IP       (1u << 2)
#define DISP_TIME     (1u << 3)
#define DISP_SIGNALS  (1u << 4)    /* one line per signal marked "show on screen" */
#define DISP_WIFI     (1u << 5)    /* network name + signal in dBm */
#define DISP_COUNT    6

typedef struct {
    uint32_t items;          /* DISP_* */
    uint32_t timeout_s;      /* screen off after this; 0 = always on */
    uint32_t contrast;       /* 0..255 */
    uint32_t wake_on_change; /* wake the screen: 0 never, WAKE_ANY a shown signal changed,
                                WAKE_SWITCH only an on/off signal flipped */
    int32_t  tz_offset_min;  /* local time = UTC + this (sent by the app) */
    /* added later: older saved settings are shorter, see settings.c */
    uint32_t page_s;         /* page flip period, s (0 = 4) */
    uint32_t dim_s;          /* dim to dim_level after this, s (0 = never) */
    uint32_t dim_level;      /* brightness when dimmed, 0..255 */
} display_cfg_t;

typedef struct settings {
    char name[32];
    uint32_t net_count;
    wifi_net_t nets[WIFI_MAX_NETS];
    display_cfg_t display;
} settings_t;

void settings_init(void);
settings_t *settings_get(void);
void settings_save(void);
/* changes whenever settings (name, Wi-Fi, screen, cloud...) change: apps re-read them */
uint32_t settings_rev(void);
void settings_touch(void);

int  settings_wifi_find(const char *ssid);
bool settings_wifi_add(const char *ssid, const char *pass);
bool settings_wifi_remove(const char *ssid);

const char *device_id(void);   /* "tor-a1b2c3" from the MAC */

/* Erases NVS settings and the config store; Wi-Fi stays if keep_wifi. Reboot after. */
void settings_factory_reset(bool keep_wifi);
