#include <stdio.h>
#include "board.h"

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S3
/* Header pins of the Lolin S3 Mini (ESP32-S3FH4R2) */
static const uint8_t PINS[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21,
                               33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 47, 48, 0, 45, 46};
#define BOARD_NAME "Lolin S3 Mini (ESP32-S3)"
#else
/* Header pins of the Lolin S2 Mini (ESP32-S2FN4R2) */
static const uint8_t PINS[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21,
                               33, 34, 35, 36, 37, 38, 39, 40, 0, 45, 46};
#define BOARD_NAME "Lolin S2 Mini (ESP32-S2)"
#endif

const char *board_reserved_reason(int pin)
{
    switch (pin) {
    case 0:  return "кнопка BOOT (загрузка)";
    case 19: case 20: return "USB";
    case 45: case 46: return "загрузочный (strapping)";
    case 26: case 27: case 28: case 29: case 30: case 31: case 32: return "флеш / PSRAM";
    default: return NULL;
    }
}

bool board_pin_exists(int pin)
{
    for (size_t i = 0; i < sizeof(PINS); i++) {
        if (PINS[i] == pin) return true;
    }
    return false;
}

bool board_pin_is_rtc(int pin)
{
    return pin >= 1 && pin <= 21 && pin != 19 && pin != 20;
}

int board_pin_adc(int pin)
{
    if (pin >= 1 && pin <= 10) return 1;
    if (pin >= 11 && pin <= 20 && pin != 19 && pin != 20) return 2;
    return 0;
}

void board_add_use(cJSON *arr, int pin, const char *fn, const char *label)
{
    if (pin <= 0) return;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "gpio", pin);
    cJSON_AddStringToObject(o, "fn", fn);
    cJSON_AddStringToObject(o, "use", label);
    cJSON_AddItemToArray(arr, o);
}

cJSON *board_pins_json(cJSON *used)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "board", BOARD_NAME);
    cJSON *pins = cJSON_AddArrayToObject(o, "pins");
    for (size_t i = 0; i < sizeof(PINS); i++) {
        int p = PINS[i];
        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "gpio", p);
        const char *r = board_reserved_reason(p);
        if (r) cJSON_AddStringToObject(it, "reserved", r);
        cJSON_AddBoolToObject(it, "rtc", board_pin_is_rtc(p));
        cJSON_AddNumberToObject(it, "adc", board_pin_adc(p));
        cJSON_AddItemToArray(pins, it);
    }
    cJSON_AddItemToObject(o, "used", used);
    return o;
}
