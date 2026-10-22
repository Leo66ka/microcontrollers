#pragma once
#include <stdbool.h>
#include "cJSON.h"

typedef struct {
    bool sta_connected;
    char sta_ip[16];
    char cur_ssid[33];   /* connected / trying */
    int  rssi;
    bool ap_active;
    char ap_ssid[33];
    char hostname[32];
} net_info_t;

/*
 * Wi-Fi with fallback:
 *  - up to WIFI_MAX_NETS saved networks: connect to the strongest one in range,
 *    re-scan and possibly switch to another one when the link drops;
 *  - no saved network, or not connected within 20 s -> also start an access
 *    point "TOR-xxxxxx" (password tears1234, controller at 192.168.4.1).
 * Advertises itself over mDNS as _tor._tcp and serves the JSON API on port 80.
 */
void net_start(void);
void net_reconnect(void);       /* saved networks changed: re-evaluate */
void net_connect_to(const char *ssid);   /* switch to this saved network now */
void net_update_name(void);
void net_set_tgbot(const char *bot);   /* Telegram bot username in mDNS ("" = none) */     /* after set_name: refresh mDNS */
void net_get_info(net_info_t *out);
/* Runs fn(arg) in the HTTP server task (where API commands run); 0 = queued */
int net_run_in_http_task(void (*fn)(void *), void *arg);
cJSON *net_scan_json(void);
cJSON *net_live_json(int samples);   /* signal + internet check; calling it speeds up sampling for 6 s */
int net_quality(int rssi);           /* 0..100 % */
int net_internet_state(void);        /* 1 online, 0 offline / no Wi-Fi, -1 not checked yet */     /* {"networks":[{ssid,rssi,secure,saved}]} or NULL */

#define AP_PASSWORD "tears1234"
