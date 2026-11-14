#pragma once
#include <stdbool.h>
#include "cJSON.h"

void display_start(void);
bool display_oled_found(void);       /* the OLED answered on the configured pins */
void display_wake(void);             /* switch the screen on (restarts the timeout) */
void display_config_changed(void);   /* settings_t.display changed: apply + wake */
bool display_is_on(void);
float display_brightness(void);       /* 0..1 of full (fades with dim_s), 0 = screen off */
void display_screen_json(cJSON *o);
int display_text(char *out, size_t size);   /* the screen as text, all pages */  /* current picture for the app preview */
