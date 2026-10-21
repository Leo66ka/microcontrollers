#pragma once
#include <stdbool.h>
#include "ulp_link.h"
#include "board.h"

#define WIFI_MAX_NETS 5

typedef struct {
    char ssid[33];
    char pass[65];        /* empty = open network */
} wifi_net_t;

/* What the OLED shows (bits of display_cfg_t.items), in this order */
#define DISP_NAME   (1u << 0)
#define DISP_PUMP   (1u << 1)
#define DISP_BAR    (1u << 2)    /* countdown bar to the shutdown / restart */
#define DISP_CONN   (1u << 3)    /* Wi-Fi / USB */
#define DISP_IP     (1u << 4)
#define DISP_TIME   (1u << 5)
#define DISP_PIN14  (1u << 6)
#define DISP_PIN10  (1u << 7)
#define DISP_PIN15  (1u << 8)
#define DISP_PIN8   (1u << 9)
#define DISP_ADC13  (1u << 10)
#define DISP_LOGS   (1u << 11)
#define DISP_COUNT  12

/* What wakes the screen up after the timeout */
#define WAKE_PRESSURE (1u << 0)  /* pressure appeared: the hydrophore switched the pump off */
#define WAKE_PUMP     (1u << 1)  /* GPIO15 changed */
#define WAKE_BUTTON   (1u << 2)  /* GPIO10 pressed */

typedef struct {
    uint32_t items;          /* DISP_* */
    uint32_t timeout_s;      /* screen off after this; 0 = always on */
    uint32_t contrast;       /* 0..255 */
    uint32_t log_lines;      /* 1..4 */
    uint32_t wake;           /* WAKE_* */
    int32_t  tz_offset_min;  /* local time = UTC + this (sent by the app) */
} display_cfg_t;

typedef struct {
    char name[32];        /* human name shown in the app */
    uint32_t net_count;
    wifi_net_t nets[WIFI_MAX_NETS];   /* saved Wi-Fi networks, the strongest one in range is used */
    pump_config_t pump;
    pump_pins_t pins;                 /* which GPIO does what (set from the app) */
    oled_cfg_t oled;
    display_cfg_t display;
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
