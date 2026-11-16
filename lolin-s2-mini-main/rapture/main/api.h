#pragma once

#include "esp_app_desc.h"

/* Version comes from PROJECT_VER in the top-level CMakeLists.txt (also inside the .bin) */
#define FW_VERSION (esp_app_get_description()->version)
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S3 && CONFIG_SPIRAM_MODE_OCT
#define FW_BOARD   "devkit_s3_n16r8"    /* 8 MB octal PSRAM (sdkconfig.defaults.n16r8) */
#elif CONFIG_IDF_TARGET_ESP32S3
#define FW_BOARD   "lolin_s3_mini"
#elif CONFIG_IDF_TARGET_ESP32C3
#define FW_BOARD   "generic_c3"
#elif CONFIG_IDF_TARGET_ESP32C6
#define FW_BOARD   "generic_c6"
#elif CONFIG_IDF_TARGET_ESP32
#define FW_BOARD   "wroom_esp32"
#else
#define FW_BOARD   "lolin_s2_mini"
#endif
#define FW_MODEL   FW_BOARD "_rapture"

/*
 * One JSON command in, one JSON reply out. Same protocol over HTTP (POST /api)
 * and USB serial (one line per request, reply line starts with "@TOR ").
 *
 * Request:  {"id": 7, "cmd": "status", ...args}
 * Reply:    {"id": 7, "ok": true, "data": {...}}  or  {"id": 7, "ok": false, "error": "..."}
 *
 * Returns a malloc'd string; caller frees it.
 */
char *api_handle(const char *request, const char *transport);
