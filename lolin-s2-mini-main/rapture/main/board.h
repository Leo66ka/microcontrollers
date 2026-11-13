/*
 * Lolin S2 Mini (ESP32-S2FN4R2) / Lolin S3 Mini (ESP32-S3FH4R2) pin facts, shared by all programs.
 * Every program reports which pins it uses; the app shows a pin map and refuses
 * conflicts.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

/* OLED (SSD1306 over I2C), configurable from the app */
typedef struct {
    uint32_t enabled;
    uint32_t sda;
    uint32_t scl;
    uint32_t addr;      /* 0x3C or 0x3D */
} oled_cfg_t;

#define OLED_DEFAULT {1, 11, 12, 0x3C}

const char *board_reserved_reason(int pin);   /* NULL if the pin may be used */
const char *board_pin_note(int pin);        /* usable, with a caveat (strapping, BOOT button), or NULL */
int  board_boot_pin(void);                  /* BOOT button GPIO: reserved, but fine as an input */
bool board_pin_exists(int pin);               /* pins on the board's headers */
bool board_pin_is_rtc(int pin);               /* usable by the ULP / held through resets */
bool board_pin_input_only(int pin);           /* S2: GPIO46; ESP32: GPIO34-39 */
int  board_pin_adc(int pin);                  /* 1 = ADC1, 2 = ADC2 (shared with Wi-Fi), 0 = none */

/* JSON helpers: {"gpio": n, "use": "...", "fn": "id"} items */
void board_add_use(cJSON *arr, int pin, const char *fn, const char *label);
cJSON *board_pins_json(cJSON *used);          /* full map: used + free + reserved pins */
