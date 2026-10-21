#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Minimal SSD1306 128x64 I2C driver with a 5x7 font (21 chars x 8 lines).
 * Text is UTF-8: Cyrillic is transliterated (the font is ASCII only). */
esp_err_t ssd1306_init(int sda, int scl, uint8_t addr);
void ssd1306_clear(void);
void ssd1306_text(int col, int line, const char *s);
esp_err_t ssd1306_flush(void);

void ssd1306_deinit(void);                   /* free the I2C bus (pins can then change) */
bool ssd1306_ready(void);
void ssd1306_power(bool on);                 /* display off saves power; RAM is kept */
void ssd1306_contrast(uint8_t value);        /* 0..255 */
/* Horizontal bar on a text line: x from col*6, width in pixels, fill 0..1000 */
void ssd1306_bar(int col, int line, int width, int fill_permille);
const uint8_t *ssd1306_framebuffer(void);    /* 1024 bytes, page-major (line * 128 + x) */
