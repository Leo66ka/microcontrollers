#pragma once
#include <stdbool.h>

/* Bluetooth LE link to the app (ESP32-S3, C3, C6; the S2 has no Bluetooth).
 * Same JSON API as HTTP and USB: the app writes request lines to the RX
 * characteristic, replies come back as notifications on TX, one line each
 * ("...}\n"), split to the connection's MTU. See ble.c. */
void ble_start(void);

/* true when this firmware has Bluetooth (chip and build) */
bool ble_available(void);

/* true while the app is connected */
bool ble_connected(void);
