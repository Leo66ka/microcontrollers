#pragma once

#include "esp_app_desc.h"

/* Version comes from PROJECT_VER in the top-level CMakeLists.txt (also inside the .bin) */
#define FW_VERSION (esp_app_get_description()->version)
#define FW_MODEL   "lolin_s2_mini_pump"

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
