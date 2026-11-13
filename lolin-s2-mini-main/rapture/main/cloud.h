/*
 * Remote access through an MQTT broker (e.g. EMQX Cloud): the board keeps one
 * outgoing TLS connection, so no VPN or open ports are needed anywhere.
 *
 * Topics (<id> = device_id(), e.g. "tor-4b59a2"):
 *   tor/<id>/req     app -> board: the same JSON commands as POST /api
 *   tor/<id>/res     board -> app: the replies (matched by "id")
 *   tor/<id>/status  retained {"online":true|false, id, name, ...}; the broker
 *                    publishes online:false by itself when the board drops off
 *
 * A backup broker (set_cloud {"backup": {...}}) takes over while the main one
 * cannot be reached; the board goes back to the main one every 30 minutes.
 *
 * The broker address and login are set by the app (set_cloud) and kept in NVS;
 * the password is never sent back. Nothing is built into the firmware.
 */
#pragma once
#include <stdbool.h>
#include "cJSON.h"

void cloud_start(void);

/* host "" turns remote access off; pass NULL keeps the saved password */
const char *cloud_set(const char *host, int port, const char *user, const char *pass);
/* backup broker, used while the main one cannot be reached (host "" = none) */
const char *cloud_set_backup(const char *host, int port, const char *user, const char *pass);
cJSON *cloud_status_json(void);

/* For link.c (boards talking to each other through the broker) */
typedef void (*cloud_msg_cb_t)(const char *topic, const char *payload);   /* in the cloud task: be quick */
bool cloud_connected(void);
void cloud_on_message(cloud_msg_cb_t cb);
void cloud_subscribe(const char *topic);                                  /* kept across reconnects */
bool cloud_publish(const char *topic, const char *payload, bool retain);  /* queued, false = dropped */
