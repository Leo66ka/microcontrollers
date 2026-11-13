/*
 * The board's preset: what every pin is, which signals exist and where each
 * signal goes. Stored as JSON (store.c), edited from the app, applied live.
 *
 * {
 *   "pins": [                                   one entry per device on the header
 *     {"type":"in",  "gpio":10, "label":"Кнопка", "pull":"up", "active_low":true, "debounce_ms":30},
 *     {"type":"out", "gpio":15, "label":"Затвор MOSFET", "active_low":false},
 *     {"type":"pwm", "gpio":16, "freq":5000},
 *     {"type":"rgb", "gpio":[1,2,3], "common_anode":false},
 *     {"type":"adc", "gpio":13, "label":"Батарея", "mul":2.0, "offset":0, "unit":"В", "decimals":2},
 *     {"type":"ws2812", "gpio":18, "count":64, "width":8, "height":8, "serpentine":true,
 *                       "order":"GRB", "brightness":40, "fx":{...base effect...}},
 *     {"type":"i2c", "gpio":[11,12], "device":"ssd1306", "addr":60},
 *     {"type":"uart","gpio":[17,18], "baud":2400, "rts":16, "cts":21,
 *                    "mode":"plain"|"flow"|"rs485", "parity":"none"|"even"|"odd", "stop":1|2}
 *       (up to two uart entries: UART1, then UART0 on the S2 / UART2 on the S3)
 *   ],
 *   "signals": [                                logical values with a name and an icon
 *     {"id":"pump", "name":"Насос", "icon":"water_drop", "kind":"bool",
 *      "src":{"type":"manual"},                 manual / pin / signal (+ op) / module
 *      "bind":[                                 any number of pins, each with its own look
 *        {"pin":15},                            out: level follows the signal
 *        {"pin":5, "inv":true},
 *        {"pin":1, "color":"#00ff00", "fx":{"fx":"blink","speed":120}},   rgb
 *        {"pin":18, "seg":[0,8], "fx":{"fx":"bar","color":"#00ff00","color2":"#ff0000"},
 *         "min":10.5, "max":14.4}             ws2812 segment
 *      ]},
 *     {"id":"bat", "name":"Батарея", "kind":"value", "unit":"В", "src":{"type":"pin","pin":13}},
 *     {"id":"bat_low", "name":"Батарея разряжена", "kind":"bool",
 *      "src":{"type":"signal","signal":"bat","op":"lt","value":11.5,"hyst":0.3}}
 *   ],
 *   "images": [{"name":"heart", "w":8, "h":8, "px":"ff0000..."}]   for matrices
 * }
 *
 * Pins are referenced by their first GPIO. Everything is checked before it is
 * applied: GPIO exists and is free, the pin can do that job (ADC, output, ...),
 * hardware limits (8 PWM channels, 3 LED strips, one I2C bus, one UART).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"
#include "mod.h"

#include "soc/soc_caps.h"
/* A preset change briefly holds two copies of cfg_t. S2/S3 keep them in PSRAM
 * (~98 KB each); C3/C6 and the classic ESP32 build have no PSRAM, so their limits are smaller (~22 KB). */
#include "sdkconfig.h"
#if CONFIG_SPIRAM
#define CFG_MAX_PINS    32
#define CFG_MAX_SIGNALS 32
#define CFG_MAX_BINDS   10      /* per signal */
#else
#define CFG_MAX_PINS    24
#define CFG_MAX_SIGNALS 16
#define CFG_MAX_BINDS   4
#endif
#define CFG_MAX_IMAGES  48
/* WS2812 outputs (RMT TX channels: S2/S3 4, C3/C6 2; one stays for IR) */
#define CFG_MAX_STRIPS  (SOC_RMT_TX_CANDIDATES_PER_GROUP > 3 ? 3 : SOC_RMT_TX_CANDIDATES_PER_GROUP)
#define CFG_MAX_LEDC    SOC_LEDC_CHANNEL_NUM   /* PWM channels: pwm = 1, rgb = 3 (S2/S3 8, C3/C6 6) */
#define CFG_MAX_LEDS    1024    /* per strip */

typedef enum {
    PIN_IN, PIN_OUT, PIN_PWM, PIN_RGB, PIN_ADC, PIN_WS2812, PIN_I2C, PIN_UART, PIN_TYPES
} pin_type_t;

/* LED effect: used for a strip's base layer, a binding, or a live command from the app */
typedef enum {
    FX_NONE,        /* transparent: what is below shows */
    FX_SOLID, FX_BLINK, FX_BREATHE, FX_RAINBOW, FX_RAINBOW_CYCLE, FX_CHASE, FX_COMET,
    FX_SCANNER, FX_SPARKLE, FX_TWINKLE, FX_FIRE, FX_GRADIENT, FX_WIPE, FX_PLASMA, FX_RAIN,
    FX_BAR,         /* value between min and max as a filled bar (color -> color2) */
    FX_LEVEL_COLOR, /* whole segment colored by value (color at min -> color2 at max) */
    FX_TEXT,        /* scrolling text (matrices), or the value as digits when text is empty */
    FX_IMAGE,       /* one image, or an animation through several */
    FX_COUNT
} fx_type_t;

#define FX_MAX_FRAMES 16

typedef struct {
    uint8_t  type;          /* fx_type_t */
    uint32_t color, color2, color3;   /* 0xRRGGBB */
    uint8_t  speed;         /* 1..255 */
    uint8_t  intensity;     /* 1..255 (density / size / tail) */
    uint8_t  brightness;    /* 0 = strip default, else 1..255 */
    int8_t   frames[FX_MAX_FRAMES];   /* image indexes, -1 = end */
    uint16_t frame_ms;
    char     text[64];
    int8_t   sig;           /* bar / level / text: signal shown (-1 = the binding's own) */
    float    vmin, vmax;    /* its range (bar 0..100 % of the segment) */
} fx_t;

typedef struct {
    pin_type_t type;
    uint8_t  gpio[4];       /* first one names the pin; rgb r,g,b; i2c sda,scl; uart tx,rx(,rts)(,cts) */
    uint8_t  ngpio;
    char     label[64];   /* UTF-8: 31 Cyrillic letters */
    bool     active_low;    /* in / out / pwm, rgb: common anode */
    uint8_t  pull;          /* in: 0 none, 1 up, 2 down */
    uint16_t debounce_ms;
    uint8_t  init;          /* out: level while no signal drives it */
    uint32_t freq;          /* pwm */
    float    mul, offset;   /* adc: value = volts at the pin * mul + offset */
    char     unit[8];
    uint8_t  decimals;
    uint16_t count;         /* ws2812 */
    uint8_t  width, height;
    bool     serpentine;
    char     order[4];      /* "GRB", "RGB", ... */
    uint8_t  brightness;
    fx_t     fx;            /* ws2812 base layer */
    char     device[12];    /* i2c */
    uint8_t  addr;
    uint32_t baud;          /* uart */
    int8_t   rts, cts;      /* uart: extra pins (also in gpio[]), -1 = none */
    uint8_t  uart_mode;     /* 0 plain, 1 RTS/CTS flow control, 2 RS-485 (RTS = DE/RE) */
    uint8_t  parity;        /* 0 none, 1 even, 2 odd */
    bool     stop2;         /* two stop bits (DMX) */
} pin_cfg_t;

typedef enum { SRC_MANUAL, SRC_PIN, SRC_SIGNAL, SRC_MODULE } src_type_t;
typedef enum { OP_SAME, OP_NOT, OP_GT, OP_LT, OP_SCALE } src_op_t;

typedef struct {
    uint8_t  pin;           /* index in cfg.pins */
    bool     inv;
    uint32_t color, color_off;   /* rgb (and ws2812 shortcut) */
    uint16_t seg_from, seg_len;  /* ws2812: 0/0 = whole strip */
    bool     has_fx, has_fx_off;
    fx_t     fx, fx_off;    /* ws2812 / rgb / out / pwm look when on / off */
    float    vmin, vmax;    /* value range for bar / level / pwm */
    uint8_t  level;         /* pwm duty when on, % */
} bind_t;

typedef struct {
    char     id[16];
    char     name[64];
    char     icon[24];
    char     unit[8];
    bool     is_value;      /* "value" (number) or "bool" */
    bool     show;          /* on the OLED / app home */
    uint8_t  decimals;
    src_type_t src;
    uint8_t  src_pin;       /* SRC_PIN: index in cfg.pins */
    uint8_t  src_sig;       /* SRC_SIGNAL: index in cfg.signals */
    uint8_t  src_mod, src_out;   /* SRC_MODULE: module index + its output */
    src_op_t op;
    float    k, hyst;       /* op threshold / scale factor */
    float    init;
    uint8_t  nbind;
    bind_t   bind[CFG_MAX_BINDS];
} sig_cfg_t;

typedef struct {
    char     name[24];
    uint8_t  w, h;
    uint8_t *px;            /* w*h*3 RGB */
} img_t;

typedef struct cfg {
    uint8_t   npins, nsignals, nimages, nmods;
    /* sized to the preset (up to CFG_MAX_*): no large block on boards without PSRAM */
    pin_cfg_t *pins;
    sig_cfg_t *signals;
    img_t     *images;
    mod_cfg_t mods[MOD_MAX];
} cfg_t;

void cfg_init(void);                  /* load from the store (or the default preset) and apply */
const cfg_t *cfg_get(void);
cJSON *cfg_json(void);                /* copy of the current preset */
uint32_t cfg_rev(void);               /* changes whenever another preset is applied */
/* Parts of the preset for modular sync: hashes {"name","pins","signals","images",
 * "modules", "module":{id: hash}}, and the asked parts ["pins", "module:<id>", ...] */
cJSON *cfg_parts_json(void);
cJSON *cfg_parts_get(cJSON *names);
/* new parameters for one module: only it restarts */
const char *cfg_module_set(const char *id, cJSON *params);
const char *cfg_name(void);           /* the preset's name */
const char *cfg_set_json(cJSON *preset, bool save);   /* check + apply (+ store); NULL = ok */
const char *cfg_patch(cJSON *part, bool save);        /* replace top-level keys (pins/signals/images/...),
                                                         "<part>_upsert" [entries], "<part>_remove" [ids] */

int cfg_pin_index(int gpio);          /* entry that owns this GPIO, -1 */
int cfg_signal_index(const char *id); /* -1 */
int cfg_image_index(const char *name);

const char *pin_type_str(pin_type_t t);
const char *fx_type_str(int t);
const char *fx_parse(cJSON *j, fx_t *out);   /* NULL = ok */
cJSON *fx_to_json(const fx_t *fx);
uint32_t cfg_color(const char *s, uint32_t def);   /* "#rrggbb" */
