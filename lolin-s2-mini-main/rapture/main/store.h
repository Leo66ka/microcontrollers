/*
 * Config store: the board's preset (JSON text) in flash at 0x320000..0x400000,
 * outside the OTA slots, so it works on boards updated over Wi-Fi (old partition
 * table) and on boards flashed over USB (table has a "cfg" partition there).
 * Two slots written alternately, each with a sequence number and CRC32: a power
 * cut while saving keeps the previous config.
 */
#pragma once
#include <stddef.h>
#include "esp_err.h"

#define STORE_MAX_LEN (0x70000 - 32)   /* bytes of JSON per slot */

char *store_load(size_t *len);            /* malloc'd, NUL-terminated; NULL if none */
esp_err_t store_save(const char *json, size_t len);
void store_erase(void);
