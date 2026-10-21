#pragma once
#include "esp_err.h"

/* Minimal SSD1306 128x64 I2C driver with a 5x7 font (21 chars x 8 lines). */
esp_err_t ssd1306_init(int sda, int scl, uint8_t addr);
void ssd1306_clear(void);
void ssd1306_text(int col, int line, const char *s);
esp_err_t ssd1306_flush(void);
