#pragma once
#include "esp_http_server.h"
#include "cJSON.h"

void ota_register(httpd_handle_t srv);   /* POST /ota */
void ota_mark_valid_when_healthy(void);  /* call once at boot */
void ota_info_json(cJSON *parent);       /* adds "ota": {...} to info */
const char *ota_rollback(void);          /* boot the program in the other slot; NULL = rebooting, else why not */
const char *ota_from_url(const char *url, bool allow_other);  /* download + install in the background; NULL = started */
