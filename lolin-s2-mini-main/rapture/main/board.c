#include <stdio.h>
#include "board.h"

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S3
/* Header pins of the Lolin S3 Mini (ESP32-S3FH4R2) */
static const uint8_t PINS[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21,
                               33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 47, 48, 0, 45, 46};
#define BOARD_NAME "Lolin S3 Mini (ESP32-S3)"
#elif CONFIG_IDF_TARGET_ESP32C3
/* ESP32-C3 boards (SuperMini, DevKitM...): every GPIO that is not the flash */
static const uint8_t PINS[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21};
#define BOARD_NAME "ESP32-C3"
#elif CONFIG_IDF_TARGET_ESP32
/* ESP32-WROOM-32 DevKit (30 / 38 pins): every GPIO that is not the flash or UART0 */
static const uint8_t PINS[] = {0, 2, 4, 5, 12, 13, 14, 15, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27,
                               32, 33, 34, 35, 36, 39, 1, 3};
#define BOARD_NAME "ESP32-WROOM-32"
#elif CONFIG_IDF_TARGET_ESP32C6
/* ESP32-C6 boards (SuperMini, DevKitC-1...): every GPIO that is not the flash / USB */
static const uint8_t PINS[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
#define BOARD_NAME "ESP32-C6"
#else
/* Header pins of the Lolin S2 Mini (ESP32-S2FN4R2) */
static const uint8_t PINS[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21,
                               33, 34, 35, 36, 37, 38, 39, 40, 0, 45, 46};
#define BOARD_NAME "Lolin S2 Mini (ESP32-S2)"
#endif

const char *board_reserved_reason(int pin)
{
#if CONFIG_IDF_TARGET_ESP32C3
    switch (pin) {
    case 9:  return "кнопка BOOT (загрузка)";
    case 18: case 19: return "USB";
    case 11: case 12: case 13: case 14: case 15: case 16: case 17: return "флеш";
    default: return NULL;
    }
#elif CONFIG_IDF_TARGET_ESP32
    switch (pin) {
    case 1: case 3: return "UART0: USB-кабель (логи, команды, прошивка)";
    case 6: case 7: case 8: case 9: case 10: case 11: return "флеш";
    default: return NULL;
    }
#elif CONFIG_IDF_TARGET_ESP32C6
    switch (pin) {
    case 9:  return "кнопка BOOT (загрузка)";
    case 12: case 13: return "USB";
    case 24: case 25: case 26: case 27: case 28: case 29: case 30: return "флеш";
    default: return NULL;
    }
#else
    switch (pin) {
    case 0:  return "кнопка BOOT (загрузка)";
    case 19: case 20: return "USB";
    case 45: case 46: return "загрузочный (strapping)";
    case 26: case 27: case 28: case 29: case 30: case 31: case 32: return "флеш / PSRAM";
    default: return NULL;
    }
#endif
}

/* Usable, with a caveat shown in the app (strapping pins read at power-up) */
const char *board_pin_note(int pin)
{
#if CONFIG_IDF_TARGET_ESP32C3
    if (pin == 8) return "встроенный светодиод; загрузочный: не тяните к земле при включении";
    if (pin == 2) return "загрузочный: не тяните к земле при включении";
#elif CONFIG_IDF_TARGET_ESP32
    if (pin == 0) return "кнопка BOOT, загрузочный: при включении не тяните к земле";
    if (pin == 2) return "загрузочный (на многих платах синий светодиод): при включении не тяните к питанию";
    if (pin == 12) return "загрузочный: при включении должен быть 0 (иначе флеш на 1,8 В и плата не стартует)";
    if (pin == 5 || pin == 15) return "загрузочный: при включении не тяните к земле";
    if (pin >= 34) return "только вход, без подтяжек";
#elif CONFIG_IDF_TARGET_ESP32C6
    if (pin == 8) return "встроенный RGB-светодиод; загрузочный: не тяните к земле при включении";
    if (pin == 15) return "загрузочный: не тяните к земле при включении";
#endif
    if (pin == board_boot_pin()) return "кнопка BOOT: можно как вход (кнопка на землю)";
    return NULL;
}

int board_boot_pin(void)
{
#if CONFIG_IDF_TARGET_ESP32C3 || CONFIG_IDF_TARGET_ESP32C6
    return 9;
#else
    return 0;
#endif
}

bool board_pin_exists(int pin)
{
    for (size_t i = 0; i < sizeof(PINS); i++) {
        if (PINS[i] == pin) return true;
    }
    return false;
}

/* S2 / S3 / ESP32: RTC GPIOs (ULP, hold, deep sleep wake-up); C3: wake-up GPIOs; C6: LP GPIOs */
bool board_pin_is_rtc(int pin)
{
#if CONFIG_IDF_TARGET_ESP32
    switch (pin) {
    case 0: case 2: case 4: case 12: case 13: case 14: case 15: case 25: case 26: case 27:
    case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39: return true;
    default: return false;
    }
#elif CONFIG_IDF_TARGET_ESP32C3
    return pin >= 0 && pin <= 5;
#elif CONFIG_IDF_TARGET_ESP32C6
    return pin >= 0 && pin <= 7;
#else
    return pin >= 1 && pin <= 21 && pin != 19 && pin != 20;
#endif
}

bool board_pin_input_only(int pin)
{
#if CONFIG_IDF_TARGET_ESP32
    return pin >= 34 && pin <= 39;
#elif CONFIG_IDF_TARGET_ESP32S2
    return pin == 46;
#else
    return false;
#endif
}

int board_pin_adc(int pin)
{
#if CONFIG_IDF_TARGET_ESP32
    if (pin >= 32 && pin <= 39) return 1;
    /* ADC2 does not work while Wi-Fi is on */
    switch (pin) {
    case 0: case 2: case 4: case 12: case 13: case 14: case 15: case 25: case 26: case 27: return 2;
    default: return 0;
    }
#elif CONFIG_IDF_TARGET_ESP32C3
    if (pin >= 0 && pin <= 4) return 1;
    if (pin == 5) return 2;
    return 0;
#elif CONFIG_IDF_TARGET_ESP32C6
    return pin >= 0 && pin <= 6 ? 1 : 0;
#else
    if (pin >= 1 && pin <= 10) return 1;
    if (pin >= 11 && pin <= 20 && pin != 19 && pin != 20) return 2;
    return 0;
#endif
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
        const char *n = board_pin_note(p);
        if (n) cJSON_AddStringToObject(it, "note", n);
        cJSON_AddBoolToObject(it, "rtc", board_pin_is_rtc(p));
        cJSON_AddNumberToObject(it, "adc", board_pin_adc(p));
        cJSON_AddItemToArray(pins, it);
    }
    cJSON_AddItemToObject(o, "used", used);
    return o;
}
