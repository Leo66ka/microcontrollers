#pragma once
#include <stdint.h>

extern const uint8_t font5x7[95][5];   /* ASCII 0x20..0x7E, column-major, LSB = top */

uint32_t font_next(const char **s);    /* next UTF-8 code point, 0 at the end */
const uint8_t *font_glyph(uint32_t cp); /* 5 columns; Cyrillic included */
