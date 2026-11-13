#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"
#include "board.h"
#include "cfg.h"
#include "hw.h"
#include "mod_drv.h"
#include "fx.h"
#include "io.h"
#include "mod.h"
#include "migrate.h"
#include "sig.h"
#include "store.h"

static const char *TAG = "cfg";

static cfg_t *s_cfg;          /* current, never NULL after cfg_init */
static cJSON *s_json;         /* current preset as JSON (source of truth for the app) */
static uint32_t s_rev;        /* +1 per applied preset: apps re-read it when it changes */
static char s_name[64];
static cJSON *s_parts;        /* content hashes per part: apps fetch only what changed */
static SemaphoreHandle_t s_lock;
static cfg_t *s_parsing;   /* images / signals are looked up here while parsing */

static const char *const PIN_TYPES_STR[PIN_TYPES] = {"in", "out", "pwm", "rgb", "adc", "ws2812", "i2c", "uart"};
static const char *const FX_STR[FX_COUNT] = {
    "none", "solid", "blink", "breathe", "rainbow", "rainbow_cycle", "chase", "comet",
    "scanner", "sparkle", "twinkle", "fire", "gradient", "wipe", "plasma", "rain",
    "bar", "level_color", "text", "image",
};

const char *pin_type_str(pin_type_t t) { return t < PIN_TYPES ? PIN_TYPES_STR[t] : "?"; }
const char *fx_type_str(int t) { return t >= 0 && t < FX_COUNT ? FX_STR[t] : "none"; }

const cfg_t *cfg_get(void) { return s_cfg; }

/* ------------------------------------------------------------------ helpers */

uint32_t cfg_color(const char *s, uint32_t def)
{
    if (!s) return def;
    if (*s == '#') s++;
    if (strlen(s) != 6) return def;
    char *end;
    uint32_t v = (uint32_t)strtoul(s, &end, 16);
    return *end ? def : v;
}

static uint32_t jcolor(cJSON *o, const char *k, uint32_t def)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    if (cJSON_IsString(v)) return cfg_color(v->valuestring, def);
    if (cJSON_IsNumber(v)) return (uint32_t)v->valuedouble & 0xFFFFFF;
    return def;
}

static double jnum(cJSON *o, const char *k, double def)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

static bool jbool(cJSON *o, const char *k, bool def)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsBool(v) ? cJSON_IsTrue(v) : def;
}

static void jstr(cJSON *o, const char *k, char *dst, size_t n, const char *def)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    const char *s = cJSON_IsString(v) ? v->valuestring : def;
    snprintf(dst, n, "%s", s ? s : "");
    /* cut at a whole UTF-8 character: a half letter breaks the JSON for the app */
    size_t len = strlen(dst);
    if (len == n - 1) {
        size_t start = len;
        while (start > 0 && ((uint8_t)dst[start - 1] & 0xC0) == 0x80) start--;
        if (start > 0) {
            uint8_t lead = (uint8_t)dst[start - 1];
            size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
            if (len - (start - 1) < need) dst[start - 1] = 0;
        }
    }
}

static int str_index(const char *s, const char *const *names, int n)
{
    for (int i = 0; i < n; i++) {
        if (s && !strcmp(s, names[i])) return i;
    }
    return -1;
}

static char s_err[160];
#define FAIL(...) do { snprintf(s_err, sizeof(s_err), __VA_ARGS__); return s_err; } while (0)

/* ------------------------------------------------------------------ effects */

const char *fx_parse(cJSON *j, fx_t *f)
{
    memset(f, 0, sizeof(*f));
    f->color = 0xFFFFFF;
    f->color2 = 0x0000FF;
    f->color3 = 0x000000;
    f->speed = 128;
    f->intensity = 128;
    f->frame_ms = 300;
    memset(f->frames, -1, sizeof(f->frames));
    f->sig = -1;
    f->vmax = 100;
    if (cJSON_IsString(j)) {   /* shortcut: "rainbow" */
        int t = str_index(j->valuestring, FX_STR, FX_COUNT);
        if (t < 0) FAIL("unknown effect \"%s\"", j->valuestring);
        f->type = (uint8_t)t;
        return NULL;
    }
    if (!cJSON_IsObject(j)) FAIL("effect: object or name expected");
    cJSON *t = cJSON_GetObjectItem(j, "fx");
    int ti = cJSON_IsString(t) ? str_index(t->valuestring, FX_STR, FX_COUNT) : FX_SOLID;
    if (ti < 0) FAIL("unknown effect \"%s\"", t->valuestring);
    f->type = (uint8_t)ti;
    f->color = jcolor(j, "color", f->color);
    f->color2 = jcolor(j, "color2", f->color2);
    f->color3 = jcolor(j, "color3", f->color3);
    f->speed = (uint8_t)fmax(1, fmin(255, jnum(j, "speed", f->speed)));
    f->intensity = (uint8_t)fmax(1, fmin(255, jnum(j, "intensity", f->intensity)));
    f->brightness = (uint8_t)fmax(0, fmin(255, jnum(j, "brightness", 0)));
    f->frame_ms = (uint16_t)fmax(20, fmin(60000, jnum(j, "frame_ms", f->frame_ms)));
    jstr(j, "text", f->text, sizeof(f->text), "");
    f->vmin = (float)jnum(j, "min", 0);
    f->vmax = (float)jnum(j, "max", 100);
    f->sig = -1;
    cJSON *sg = cJSON_GetObjectItem(j, "signal");
    if (cJSON_IsString(sg)) {
        const cfg_t *c = s_parsing ? s_parsing : s_cfg;
        for (int i = 0; c && i < c->nsignals; i++) if (!strcmp(c->signals[i].id, sg->valuestring)) f->sig = (int8_t)i;
        if (f->sig < 0) FAIL("effect: no signal \"%s\"", sg->valuestring);
    }
    cJSON *im = cJSON_GetObjectItem(j, "image"), *it;
    if (cJSON_IsString(im)) {
        int k = cfg_image_index(im->valuestring);
        if (k < 0) FAIL("no image \"%s\"", im->valuestring);
        f->frames[0] = (int8_t)k;
    }
    cJSON *fr = cJSON_GetObjectItem(j, "frames");
    int n = 0;
    cJSON_ArrayForEach(it, fr) {
        if (n >= FX_MAX_FRAMES) break;
        int k = cJSON_IsString(it) ? cfg_image_index(it->valuestring) : -1;
        if (k < 0) FAIL("animation: no image \"%s\"", cJSON_IsString(it) ? it->valuestring : "?");
        f->frames[n++] = (int8_t)k;
    }
    return NULL;
}

static void put_color(cJSON *o, const char *k, uint32_t c)
{
    char b[8];
    snprintf(b, sizeof(b), "#%06lx", (unsigned long)(c & 0xFFFFFF));
    cJSON_AddStringToObject(o, k, b);
}

cJSON *fx_to_json(const fx_t *f)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "fx", fx_type_str(f->type));
    put_color(o, "color", f->color);
    put_color(o, "color2", f->color2);
    put_color(o, "color3", f->color3);
    cJSON_AddNumberToObject(o, "speed", f->speed);
    cJSON_AddNumberToObject(o, "intensity", f->intensity);
    if (f->brightness) cJSON_AddNumberToObject(o, "brightness", f->brightness);
    if (f->text[0]) cJSON_AddStringToObject(o, "text", f->text);
    if (f->sig >= 0 && s_cfg && f->sig < s_cfg->nsignals) cJSON_AddStringToObject(o, "signal", s_cfg->signals[f->sig].id);
    if (f->type == FX_BAR || f->type == FX_LEVEL_COLOR) {
        cJSON_AddNumberToObject(o, "min", f->vmin);
        cJSON_AddNumberToObject(o, "max", f->vmax);
    }
    if (f->frames[0] >= 0) {
        cJSON *a = cJSON_AddArrayToObject(o, "frames");
        for (int i = 0; i < FX_MAX_FRAMES && f->frames[i] >= 0; i++) {
            const cfg_t *c = s_cfg;
            if (c && f->frames[i] < c->nimages) cJSON_AddItemToArray(a, cJSON_CreateString(c->images[f->frames[i]].name));
        }
        cJSON_AddNumberToObject(o, "frame_ms", f->frame_ms);
    }
    return o;
}

/* ------------------------------------------------------------------ parsing */


int cfg_image_index(const char *name)
{
    const cfg_t *c = s_parsing ? s_parsing : s_cfg;
    if (!c || !name) return -1;
    for (int i = 0; i < c->nimages; i++) {
        if (!strcmp(c->images[i].name, name)) return i;
    }
    return -1;
}

static int pin_index_in(const cfg_t *c, int gpio)
{
    for (int i = 0; i < c->npins; i++) {
        for (int k = 0; k < c->pins[i].ngpio; k++) {
            if (c->pins[i].gpio[k] == gpio) return i;
        }
    }
    return -1;
}

int cfg_pin_index(int gpio) { return s_cfg ? pin_index_in(s_cfg, gpio) : -1; }

int cfg_signal_index(const char *id)
{
    if (!s_cfg || !id) return -1;
    for (int i = 0; i < s_cfg->nsignals; i++) {
        if (!strcmp(s_cfg->signals[i].id, id)) return i;
    }
    return -1;
}

static void free_cfg(cfg_t *c)
{
    if (!c) return;
    for (int i = 0; i < c->nimages; i++) free(c->images[i].px);
    for (int i = 0; i < c->nmods; i++) cJSON_Delete(c->mods[i].p);
    free(c->pins);
    free(c->signals);
    free(c->images);
    free(c);
}

static int hexval(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static const char *parse_images(cJSON *arr, cfg_t *c)
{
    cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (c->nimages >= CFG_MAX_IMAGES) FAIL("too many images (max %d)", CFG_MAX_IMAGES);
        img_t *im = &c->images[c->nimages];
        jstr(it, "name", im->name, sizeof(im->name), "");
        if (!im->name[0]) FAIL("image without a name");
        if (cfg_image_index(im->name) >= 0) FAIL("image \"%s\" twice", im->name);
        int w = (int)jnum(it, "w", 8), h = (int)jnum(it, "h", 8);
        if (w < 1 || h < 1 || w > 64 || h > 64) FAIL("image \"%s\": size 1..64", im->name);
        cJSON *px = cJSON_GetObjectItem(it, "px");
        size_t need = (size_t)w * h * 3;
        if (!cJSON_IsString(px) || strlen(px->valuestring) != need * 2) FAIL("image \"%s\": px must be %u hex chars", im->name, (unsigned)(need * 2));
        im->px = malloc(need);
        if (!im->px) FAIL("no memory for images");
        for (size_t k = 0; k < need; k++) {
            int a = hexval(px->valuestring[2 * k]), b = hexval(px->valuestring[2 * k + 1]);
            if (a < 0 || b < 0) { free(im->px); im->px = NULL; FAIL("image \"%s\": bad hex", im->name); }
            im->px[k] = (uint8_t)(a << 4 | b);
        }
        im->w = (uint8_t)w;
        im->h = (uint8_t)h;
        c->nimages++;
    }
    return NULL;
}

static const char *parse_gpio_list(cJSON *g, pin_cfg_t *p, int want)
{
    p->ngpio = 0;
    if (cJSON_IsNumber(g)) {
        p->gpio[p->ngpio++] = (uint8_t)g->valuedouble;
    } else if (cJSON_IsArray(g)) {
        cJSON *it;
        cJSON_ArrayForEach(it, g) {
            if (!cJSON_IsNumber(it) || p->ngpio >= want) FAIL("%s: bad gpio list", pin_type_str(p->type));
            p->gpio[p->ngpio++] = (uint8_t)it->valuedouble;
        }
    }
    if (p->ngpio != want) FAIL("%s needs %d GPIO%s", pin_type_str(p->type), want, want > 1 ? "s" : "");
    return NULL;
}

static bool can_output(int g)
{
    if (board_pin_input_only(g)) return false;   /* S2 GPIO46, ESP32 GPIO34-39 */
    return board_pin_exists(g) && !board_reserved_reason(g);
}

static const char *parse_pins(cJSON *arr, cfg_t *c)
{
    int ledc = 0, strips = 0, i2c = 0, uart = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (c->npins >= CFG_MAX_PINS) FAIL("too many pins (max %d)", CFG_MAX_PINS);
        pin_cfg_t *p = &c->pins[c->npins];
        memset(p, 0, sizeof(*p));
        cJSON *t = cJSON_GetObjectItem(it, "type");
        int ti = cJSON_IsString(t) ? str_index(t->valuestring, PIN_TYPES_STR, PIN_TYPES) : -1;
        if (ti < 0) FAIL("pin %d: unknown type", c->npins + 1);
        p->type = (pin_type_t)ti;
        int want = p->type == PIN_RGB ? 3 : (p->type == PIN_I2C || p->type == PIN_UART) ? 2 : 1;
        const char *e = parse_gpio_list(cJSON_GetObjectItem(it, "gpio"), p, want);
        if (e) return e;
        jstr(it, "label", p->label, sizeof(p->label), "");
        p->rts = p->cts = -1;
        if (p->type == PIN_UART) {   /* optional RTS / CTS: extra entries of gpio[] */
            int r = (int)jnum(it, "rts", 0), ct = (int)jnum(it, "cts", 0);
            if (r > 0) { p->rts = (int8_t)r; p->gpio[p->ngpio++] = (uint8_t)r; }
            if (ct > 0) { p->cts = (int8_t)ct; p->gpio[p->ngpio++] = (uint8_t)ct; }
            cJSON *md = cJSON_GetObjectItem(it, "mode");
            const char *ms = cJSON_IsString(md) ? md->valuestring : "plain";
            p->uart_mode = !strcmp(ms, "flow") ? 1 : !strcmp(ms, "rs485") ? 2 : 0;
            if (p->uart_mode == 2 && p->rts < 0) FAIL("UART RS-485: choose the RTS pin (to DE/RE of the transceiver)");
            if (p->uart_mode == 1 && p->rts < 0 && p->cts < 0) FAIL("UART flow control: choose RTS and/or CTS");
            cJSON *pa = cJSON_GetObjectItem(it, "parity");
            p->parity = cJSON_IsString(pa) ? (!strcmp(pa->valuestring, "even") ? 1 : !strcmp(pa->valuestring, "odd") ? 2 : 0) : 0;
            p->stop2 = jnum(it, "stop", 1) == 2;
        }
        for (int k = 0; k < p->ngpio; k++) {
            int g = p->gpio[k];
            const char *who = p->label[0] ? p->label : pin_type_str(p->type);
            if (!board_pin_exists(g)) FAIL("%s: GPIO%d is not on the board", who, g);
            bool input_only_ok = p->type == PIN_IN && g == board_boot_pin();   /* BOOT button as an input */
            if (board_reserved_reason(g) && !input_only_ok) FAIL("%s: GPIO%d is reserved (%s)", who, g, board_reserved_reason(g));
            if (pin_index_in(c, g) >= 0) FAIL("GPIO%d used twice (%s)", g, who);
            for (int m = 0; m < k; m++) if (p->gpio[m] == g) FAIL("%s: GPIO%d twice", who, g);
            bool uart_in = p->type == PIN_UART && (k == 1 || g == p->cts);   /* RX, CTS: inputs */
            if (p->type != PIN_IN && p->type != PIN_ADC && !uart_in && !can_output(g))
                FAIL("%s: GPIO%d cannot be an output", who, g);
        }
        p->active_low = jbool(it, "active_low", false) || jbool(it, "common_anode", false);
        cJSON *pull = cJSON_GetObjectItem(it, "pull");
        p->pull = cJSON_IsString(pull) ? (!strcmp(pull->valuestring, "up") ? 1 : !strcmp(pull->valuestring, "down") ? 2 : 0)
                                       : (p->type == PIN_IN ? 1 : 0);
        p->debounce_ms = (uint16_t)fmax(0, fmin(5000, jnum(it, "debounce_ms", 30)));
        p->init = jbool(it, "init", false);
        p->freq = (uint32_t)fmax(10, fmin(40000, jnum(it, "freq", 5000)));
        p->mul = (float)jnum(it, "mul", 1.0);
        p->offset = (float)jnum(it, "offset", 0.0);
        jstr(it, "unit", p->unit, sizeof(p->unit), "В");
        p->decimals = (uint8_t)fmax(0, fmin(4, jnum(it, "decimals", 2)));
        p->count = (uint16_t)fmax(1, fmin(CFG_MAX_LEDS, jnum(it, "count", 1)));
        p->width = (uint8_t)fmax(0, fmin(64, jnum(it, "width", 0)));
        p->height = (uint8_t)fmax(0, fmin(64, jnum(it, "height", 0)));
        p->serpentine = jbool(it, "serpentine", false);
        jstr(it, "order", p->order, sizeof(p->order), "GRB");
        p->brightness = (uint8_t)fmax(1, fmin(255, jnum(it, "brightness", 40)));
        jstr(it, "device", p->device, sizeof(p->device), "ssd1306");
        p->addr = (uint8_t)jnum(it, "addr", 0x3C);
        p->baud = (uint32_t)fmax(300, fmin(921600, jnum(it, "baud", 2400)));
        switch (p->type) {
        case PIN_PWM: ledc += 1; break;
        case PIN_RGB: ledc += 3; break;
        case PIN_ADC:
            if (!board_pin_adc(p->gpio[0])) FAIL("%s: GPIO%d has no ADC (use GPIO1-20)", p->label[0] ? p->label : "adc", p->gpio[0]);
            if (p->mul == 0) FAIL("adc: multiplier must not be 0");
            break;
        case PIN_WS2812: {
            strips++;
            if (p->width && p->height && p->width * p->height > p->count) FAIL("matrix %dx%d needs %d LEDs", p->width, p->height, p->width * p->height);
            if (strlen(p->order) != 3) FAIL("ws2812: order like GRB");
            break;   /* its base effect is parsed after the signals (parse()) */
        }
        case PIN_I2C: i2c++; break;
        case PIN_UART: uart++; break;
        default: break;
        }
        c->npins++;
    }
    if (ledc > CFG_MAX_LEDC) FAIL("PWM channels: %d used, max %d (PWM pin = 1, RGB = 3)", ledc, CFG_MAX_LEDC);
    if (strips > CFG_MAX_STRIPS) FAIL("LED strips: max %d", CFG_MAX_STRIPS);
    if (i2c > 1) FAIL("only one I2C bus");
    if (uart > 2) FAIL("UART: two at most");
    return NULL;
}

static const char *parse_modules(cJSON *arr, cfg_t *c)
{
    cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (c->nmods >= MOD_MAX) FAIL("too many modules (max %d)", MOD_MAX);
        mod_cfg_t *m = &c->mods[c->nmods];
        memset(m, 0, sizeof(*m));
        jstr(it, "id", m->id, sizeof(m->id), "");
        if (!m->id[0]) snprintf(m->id, sizeof(m->id), "m%d", c->nmods + 1);
        for (int k = 0; k < c->nmods; k++) if (!strcmp(c->mods[k].id, m->id)) FAIL("module id \"%s\" twice", m->id);
        jstr(it, "name", m->name, sizeof(m->name), m->id);
        jstr(it, "icon", m->icon, sizeof(m->icon), "");
        cJSON *t = cJSON_GetObjectItem(it, "type");
        int ti = cJSON_IsString(t) ? mod_type_parse(t->valuestring) : -1;
        if (ti < 0) FAIL("%s: unknown module type", m->name);
        m->type = (mod_type_t)ti;
        if (m->type == MOD_DRV) m->drv = mod_drv_find(t->valuestring);
        m->p = cJSON_Duplicate(it, true);
        c->nmods++;
        /* pins driven by the module itself (pump_guard ULP) must be free */
        int g[8];
        int n = mod_owned_gpios(m, g, 8);
        for (int k = 0; k < n; k++) {
            if (!board_pin_exists(g[k])) FAIL("%s: GPIO%d is not on the board", m->name, g[k]);
            if (pin_index_in(c, g[k]) >= 0) FAIL("%s: GPIO%d is already a pin of the preset", m->name, g[k]);
            for (int o = 0; o < c->nmods - 1; o++) {
                int g2[8];
                int n2 = mod_owned_gpios(&c->mods[o], g2, 8);
                for (int q = 0; q < n2; q++) if (g2[q] == g[k]) FAIL("GPIO%d used by %s and %s", g[k], c->mods[o].name, m->name);
            }
        }
    }
    return NULL;
}

static const char *const SRC_STR[] = {"manual", "pin", "signal", "module"};
static const char *const OP_STR[] = {"same", "not", "gt", "lt", "scale"};

static const char *parse_signals(cJSON *arr, cfg_t *c)
{
    cJSON *it;
    /* ids first, so signals can refer to later ones */
    cJSON_ArrayForEach(it, arr) {
        if (c->nsignals >= CFG_MAX_SIGNALS) FAIL("too many signals (max %d)", CFG_MAX_SIGNALS);
        sig_cfg_t *s = &c->signals[c->nsignals];
        memset(s, 0, sizeof(*s));
        jstr(it, "id", s->id, sizeof(s->id), "");
        if (!s->id[0]) snprintf(s->id, sizeof(s->id), "s%d", c->nsignals + 1);
        for (int k = 0; k < c->nsignals; k++) if (!strcmp(c->signals[k].id, s->id)) FAIL("signal id \"%s\" twice", s->id);
        c->nsignals++;
    }
    int idx = 0;
    cJSON_ArrayForEach(it, arr) {
        sig_cfg_t *s = &c->signals[idx++];
        jstr(it, "name", s->name, sizeof(s->name), s->id);
        jstr(it, "icon", s->icon, sizeof(s->icon), "");
        jstr(it, "unit", s->unit, sizeof(s->unit), "");
        cJSON *kind = cJSON_GetObjectItem(it, "kind");
        s->is_value = cJSON_IsString(kind) && !strcmp(kind->valuestring, "value");
        s->show = jbool(it, "show", true);
        s->decimals = (uint8_t)fmax(0, fmin(4, jnum(it, "decimals", 2)));
        s->init = (float)jnum(it, "init", 0);
        cJSON *src = cJSON_GetObjectItem(it, "src");
        cJSON *st = cJSON_GetObjectItem(src, "type");
        int sti = cJSON_IsString(st) ? str_index(st->valuestring, SRC_STR, 4) : 0;
        if (sti < 0) FAIL("%s: unknown source", s->name);
        s->src = (src_type_t)sti;
        if (s->src == SRC_PIN) {
            int g = (int)jnum(src, "pin", -1);
            int pi = pin_index_in(c, g);
            if (pi < 0) FAIL("%s: source GPIO%d is not set up", s->name, g);
            if (c->pins[pi].type != PIN_IN && c->pins[pi].type != PIN_ADC) FAIL("%s: GPIO%d is not an input", s->name, g);
            s->src_pin = (uint8_t)pi;
            if (c->pins[pi].type == PIN_ADC) {
                s->is_value = true;
                if (!s->unit[0]) snprintf(s->unit, sizeof(s->unit), "%s", c->pins[pi].unit);
            }
        } else if (s->src == SRC_SIGNAL) {
            cJSON *sid = cJSON_GetObjectItem(src, "signal");
            int k = -1;
            for (int m = 0; m < c->nsignals && cJSON_IsString(sid); m++) if (!strcmp(c->signals[m].id, sid->valuestring)) k = m;
            if (k < 0 || k == idx - 1) FAIL("%s: source signal not found", s->name);
            s->src_sig = (uint8_t)k;
            cJSON *op = cJSON_GetObjectItem(src, "op");
            int oi = cJSON_IsString(op) ? str_index(op->valuestring, OP_STR, 5) : 0;
            if (oi < 0) FAIL("%s: op same / not / gt / lt / scale", s->name);
            s->op = (src_op_t)oi;
            s->k = (float)jnum(src, "value", s->op == OP_SCALE ? 1 : 0);
            s->hyst = (float)fmax(0, jnum(src, "hyst", 0));
            if (s->op == OP_SCALE || s->op == OP_SAME) s->is_value = s->is_value || c->signals[k].is_value;
            if (s->op == OP_GT || s->op == OP_LT || s->op == OP_NOT) s->is_value = false;
        } else if (s->src == SRC_MODULE) {
            cJSON *mid = cJSON_GetObjectItem(src, "module"), *out = cJSON_GetObjectItem(src, "out");
            int k = -1;
            for (int m = 0; m < c->nmods && cJSON_IsString(mid); m++) if (!strcmp(c->mods[m].id, mid->valuestring)) k = m;
            if (k < 0) FAIL("%s: source module not found", s->name);
            int o = cJSON_IsString(out) ? mod_out_index(&c->mods[k], out->valuestring) : -1;
            if (o < 0) FAIL("%s: module %s has no output \"%s\"", s->name, c->mods[k].name, cJSON_IsString(out) ? out->valuestring : "?");
            s->src_mod = (uint8_t)k;
            s->src_out = (uint8_t)o;
            s->is_value = mod_out_is_value(&c->mods[k], o);
        }
        cJSON *binds = cJSON_GetObjectItem(it, "bind"), *b;
        cJSON_ArrayForEach(b, binds) {
            if (s->nbind >= CFG_MAX_BINDS) FAIL("%s: max %d outputs per signal", s->name, CFG_MAX_BINDS);
            bind_t *bd = &s->bind[s->nbind];
            memset(bd, 0, sizeof(*bd));
            int g = (int)jnum(b, "pin", -1);
            int pi = pin_index_in(c, g);
            if (pi < 0) FAIL("%s: output GPIO%d is not set up", s->name, g);
            pin_type_t pt = c->pins[pi].type;
            if (pt != PIN_OUT && pt != PIN_PWM && pt != PIN_RGB && pt != PIN_WS2812)
                FAIL("%s: GPIO%d (%s) is not an output", s->name, g, pin_type_str(pt));
            bd->pin = (uint8_t)pi;
            bd->inv = jbool(b, "inv", false);
            bd->color = jcolor(b, "color", 0xFFFFFF);
            bd->color_off = jcolor(b, "color_off", 0x000000);
            bd->level = (uint8_t)fmax(0, fmin(100, jnum(b, "level", 100)));
            bd->vmin = (float)jnum(b, "min", 0);
            bd->vmax = (float)jnum(b, "max", 100);
            cJSON *seg = cJSON_GetObjectItem(b, "seg");
            if (cJSON_IsArray(seg) && cJSON_GetArraySize(seg) == 2) {
                int from = (int)cJSON_GetArrayItem(seg, 0)->valuedouble, len = (int)cJSON_GetArrayItem(seg, 1)->valuedouble;
                if (from < 0 || len < 1 || from + len > c->pins[pi].count) FAIL("%s: segment outside the strip (%d LEDs)", s->name, c->pins[pi].count);
                bd->seg_from = (uint16_t)from;
                bd->seg_len = (uint16_t)len;
            }
            cJSON *fx = cJSON_GetObjectItem(b, "fx");
            if (fx) {
                const char *e = fx_parse(fx, &bd->fx);
                if (e) return e;
                bd->has_fx = true;
            }
            cJSON *fxo = cJSON_GetObjectItem(b, "fx_off");
            if (fxo) {
                const char *e = fx_parse(fxo, &bd->fx_off);
                if (e) return e;
                bd->has_fx_off = true;
            }
            s->nbind++;
        }
    }
    return NULL;
}

/* room for the preset's entries only (the parsers still stop at the limit) */
static void *alloc_for(cJSON *arr, int max, size_t each)
{
    int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    if (n > max) n = max;
    return calloc(n ? n : 1, each);
}

static const char *parse(cJSON *j, cfg_t *c)
{
    c->images = alloc_for(cJSON_GetObjectItem(j, "images"), CFG_MAX_IMAGES, sizeof(img_t));
    c->pins = alloc_for(cJSON_GetObjectItem(j, "pins"), CFG_MAX_PINS, sizeof(pin_cfg_t));
    c->signals = alloc_for(cJSON_GetObjectItem(j, "signals"), CFG_MAX_SIGNALS, sizeof(sig_cfg_t));
    if (!c->images || !c->pins || !c->signals) return "no memory";
    s_parsing = c;
    const char *e = parse_images(cJSON_GetObjectItem(j, "images"), c);
    if (!e) e = parse_pins(cJSON_GetObjectItem(j, "pins"), c);
    if (!e) e = parse_modules(cJSON_GetObjectItem(j, "modules"), c);
    if (!e) e = parse_signals(cJSON_GetObjectItem(j, "signals"), c);
    for (int i = 0; !e && i < c->nmods; i++) e = mod_check(c, i);
    if (!e) {
        /* strip base effects may show a signal: parse them again now that signals exist */
        cJSON *it;
        int i = 0;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(j, "pins")) {
            cJSON *fx = cJSON_GetObjectItem(it, "fx");
            if (fx && c->pins[i].type == PIN_WS2812) e = fx_parse(fx, &c->pins[i].fx);
            if (e) break;
            i++;
        }
    }
    s_parsing = NULL;
    return e;
}

/* ------------------------------------------------------------------ default preset */

static cJSON *default_preset(void)
{
#if CONFIG_IDF_TARGET_ESP32C3
    /* C3 Super Mini: blue LED on GPIO8, lit at low; no screen (add it in the app) */
    const char *js =
        "{\"name\":\"Пусто\",\"pins\":["
        "{\"type\":\"out\",\"gpio\":8,\"label\":\"Светодиод на плате\",\"active_low\":true}],"
        "\"signals\":[{\"id\":\"led\",\"name\":\"Светодиод\",\"icon\":\"lightbulb\",\"kind\":\"bool\","
        "\"src\":{\"type\":\"manual\"},\"bind\":[{\"pin\":8}]}]}";
#elif CONFIG_IDF_TARGET_ESP32C6
    /* C6 Super Mini: WS2812 on GPIO8; no screen (add it in the app) */
    const char *js =
        "{\"name\":\"Пусто\",\"pins\":["
        "{\"type\":\"ws2812\",\"gpio\":8,\"label\":\"RGB на плате\",\"count\":1,\"brightness\":30}],"
        "\"signals\":[{\"id\":\"led\",\"name\":\"Светодиод\",\"icon\":\"lightbulb\",\"kind\":\"bool\","
        "\"src\":{\"type\":\"manual\"},\"bind\":[{\"pin\":8,\"fx\":{\"fx\":\"solid\",\"color\":\"#00a0ff\"}}]}]}";
#elif CONFIG_IDF_TARGET_ESP32
    /* ESP32-WROOM DevKit: OLED on the usual I2C pins 21 / 22; the rest is added in the app */
    const char *js =
        "{\"name\":\"Пусто\",\"pins\":["
        "{\"type\":\"i2c\",\"gpio\":[21,22],\"label\":\"Экран\",\"device\":\"ssd1306\",\"addr\":60}],"
        "\"signals\":[]}";
#elif CONFIG_IDF_TARGET_ESP32S3
    const char *js =
        "{\"name\":\"Пусто\",\"pins\":["
        "{\"type\":\"i2c\",\"gpio\":[11,12],\"label\":\"Экран\",\"device\":\"ssd1306\",\"addr\":60},"
        "{\"type\":\"ws2812\",\"gpio\":47,\"label\":\"RGB на плате\",\"count\":1,\"brightness\":30}],"
        "\"signals\":[{\"id\":\"led\",\"name\":\"Светодиод\",\"icon\":\"lightbulb\",\"kind\":\"bool\","
        "\"src\":{\"type\":\"manual\"},\"bind\":[{\"pin\":47,\"fx\":{\"fx\":\"solid\",\"color\":\"#00a0ff\"}}]}]}";
#else
    const char *js =
        "{\"name\":\"Пусто\",\"pins\":["
        "{\"type\":\"i2c\",\"gpio\":[11,12],\"label\":\"Экран\",\"device\":\"ssd1306\",\"addr\":60},"
        "{\"type\":\"out\",\"gpio\":15,\"label\":\"Светодиод на плате\"}],"
        "\"signals\":[{\"id\":\"led\",\"name\":\"Светодиод\",\"icon\":\"lightbulb\",\"kind\":\"bool\","
        "\"src\":{\"type\":\"manual\"},\"bind\":[{\"pin\":15}]}]}";
#endif
    return cJSON_Parse(js);
}

/* ------------------------------------------------------------------ apply */

/* ------------------------------------------------------------------ parts
 * "name", "pins", "signals", "images", "modules" (the list: ids + order) and
 * "module:<id>" for every module. Hash = CRC32 of the part's JSON text: the
 * same content always gives the same hash, also after a reboot. */

static const char *const PART_ARRAYS[] = {"pins", "signals", "images", "modules"};

static uint32_t crc_of(cJSON *j)
{
    char *t = j ? cJSON_PrintUnformatted(j) : NULL;
    uint32_t c = t ? esp_rom_crc32_le(0, (const uint8_t *)t, strlen(t)) : 0;
    free(t);
    return c;
}

static void add_hash(cJSON *o, const char *k, uint32_t h)
{
    char b[12];
    snprintf(b, sizeof(b), "%08lx", (unsigned long)h);
    cJSON_AddStringToObject(o, k, b);
}

/* called with s_lock held, after s_json changed */
static void parts_update(void)
{
    cJSON *p = cJSON_CreateObject();
    add_hash(p, "name", crc_of(cJSON_GetObjectItem(s_json, "name")));
    for (size_t i = 0; i < 3; i++) add_hash(p, PART_ARRAYS[i], crc_of(cJSON_GetObjectItem(s_json, PART_ARRAYS[i])));
    cJSON *ids = cJSON_CreateArray(), *it, *mods = cJSON_AddObjectToObject(p, "module");
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(s_json, "modules")) {
        cJSON *id = cJSON_GetObjectItem(it, "id");
        if (!cJSON_IsString(id)) continue;
        cJSON_AddItemToArray(ids, cJSON_CreateString(id->valuestring));
        add_hash(mods, id->valuestring, crc_of(it));
    }
    add_hash(p, "modules", crc_of(ids));
    cJSON_Delete(ids);
    cJSON_Delete(s_parts);
    s_parts = p;
}

cJSON *cfg_parts_json(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON *j = s_parts ? cJSON_Duplicate(s_parts, true) : cJSON_CreateObject();
    xSemaphoreGive(s_lock);
    return j;
}

/* {"pins": [...], "module:boiler": {...}} for the asked parts */
cJSON *cfg_parts_get(cJSON *names)
{
    cJSON *o = cJSON_CreateObject(), *it;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON_ArrayForEach(it, names) {
        if (!cJSON_IsString(it) || cJSON_GetObjectItem(o, it->valuestring)) continue;
        const char *n = it->valuestring;
        if (!strncmp(n, "module:", 7)) {
            cJSON *m;
            cJSON_ArrayForEach(m, cJSON_GetObjectItem(s_json, "modules")) {
                cJSON *id = cJSON_GetObjectItem(m, "id");
                if (cJSON_IsString(id) && !strcmp(id->valuestring, n + 7)) cJSON_AddItemToObject(o, n, cJSON_Duplicate(m, true));
            }
        } else if (!strcmp(n, "modules")) {   /* only ids, in order */
            cJSON *a = cJSON_AddArrayToObject(o, n), *m;
            cJSON_ArrayForEach(m, cJSON_GetObjectItem(s_json, "modules")) {
                cJSON *id = cJSON_GetObjectItem(m, "id");
                if (cJSON_IsString(id)) cJSON_AddItemToArray(a, cJSON_CreateString(id->valuestring));
            }
        } else {
            cJSON *v = cJSON_GetObjectItem(s_json, n);
            if (v) cJSON_AddItemToObject(o, n, cJSON_Duplicate(v, true));
        }
    }
    xSemaphoreGive(s_lock);
    return o;
}

/* identity of an entry inside a part: id / name / first GPIO */
static bool same_entry(const char *part, cJSON *a, cJSON *b)
{
    if (!strcmp(part, "pins")) {
        cJSON *ga = cJSON_GetObjectItem(a, "gpio"), *gb = cJSON_GetObjectItem(b, "gpio");
        if (cJSON_IsArray(ga)) ga = cJSON_GetArrayItem(ga, 0);
        if (cJSON_IsArray(gb)) gb = cJSON_GetArrayItem(gb, 0);
        return cJSON_IsNumber(ga) && cJSON_IsNumber(gb) && ga->valuedouble == gb->valuedouble;
    }
    const char *k = !strcmp(part, "images") ? "name" : "id";
    cJSON *x = cJSON_GetObjectItem(a, k), *y = cJSON_GetObjectItem(b, k);
    return cJSON_IsString(x) && cJSON_IsString(y) && !strcmp(x->valuestring, y->valuestring);
}

/* "<part>_upsert": [entries] replaces / appends by identity, "<part>_remove": [ids / gpios] */
static void apply_entry_edits(cJSON *j, cJSON *part_msg)
{
    for (size_t p = 0; p < 4; p++) {
        const char *part = PART_ARRAYS[p];
        char k[24];
        cJSON *arr = cJSON_GetObjectItem(j, part);
        if (!arr) arr = cJSON_AddArrayToObject(j, part);
        snprintf(k, sizeof(k), "%s_remove", part);
        cJSON *rm = cJSON_GetObjectItem(part_msg, k), *it;
        cJSON_ArrayForEach(it, rm) {
            for (int i = cJSON_GetArraySize(arr) - 1; i >= 0; i--) {
                cJSON *e = cJSON_GetArrayItem(arr, i);
                cJSON *key = cJSON_CreateObject();
                cJSON_AddItemToObject(key, !strcmp(part, "pins") ? "gpio" : !strcmp(part, "images") ? "name" : "id", cJSON_Duplicate(it, true));
                if (same_entry(part, e, key)) cJSON_DeleteItemFromArray(arr, i);
                cJSON_Delete(key);
            }
        }
        snprintf(k, sizeof(k), "%s_upsert", part);
        cJSON *up = cJSON_GetObjectItem(part_msg, k);
        cJSON_ArrayForEach(it, up) {
            bool done = false;
            for (int i = 0; i < cJSON_GetArraySize(arr) && !done; i++) {
                if (same_entry(part, cJSON_GetArrayItem(arr, i), it)) {
                    cJSON_ReplaceItemInArray(arr, i, cJSON_Duplicate(it, true));
                    done = true;
                }
            }
            if (!done) cJSON_AddItemToArray(arr, cJSON_Duplicate(it, true));
        }
    }
}

const char *cfg_set_json(cJSON *preset, bool save)
{
    if (!cJSON_IsObject(preset)) return "preset must be a JSON object";
    cfg_t *c = calloc(1, sizeof(cfg_t));
    if (!c) return "no memory";
    const char *e = parse(preset, c);
    if (e) {
        free_cfg(c);
        return e;
    }
    if (save) {
        char *txt = cJSON_PrintUnformatted(preset);
        if (!txt) { free_cfg(c); return "no memory"; }
        esp_err_t se = store_save(txt, strlen(txt));
        free(txt);
        if (se != ESP_OK) { free_cfg(c); FAIL("saving failed: %s", esp_err_to_name(se)); }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cfg_t *old = s_cfg;
    cJSON *old_json = s_json;
    /* stop the signal and LED tasks, swap the hardware, start them on the new preset */
    sig_pause();
    fx_pause();
    mod_pause();   /* module drivers let go of their hardware */
    hw_apply(c);   /* shared I2C bus */
    s_cfg = c;
    s_json = cJSON_Duplicate(preset, true);
    io_apply(old, c);
    mod_apply(c);   /* resumes */
    sig_apply(c);   /* resumes */
    fx_apply(c);    /* resumes */
    cJSON *nm = cJSON_GetObjectItem(preset, "name");
    snprintf(s_name, sizeof(s_name), "%s", cJSON_IsString(nm) ? nm->valuestring : "");
    s_rev++;
    parts_update();
    xSemaphoreGive(s_lock);
    free_cfg(old);
    cJSON_Delete(old_json);
    ESP_LOGI(TAG, "preset applied: %d pins, %d modules, %d signals, %d images", c->npins, c->nmods, c->nsignals, c->nimages);
    return NULL;
}

const char *cfg_patch(cJSON *part, bool save)
{
    if (!cJSON_IsObject(part)) return "object expected";
    cJSON *j = cfg_json();
    cJSON *it;
    cJSON_ArrayForEach(it, part) {
        if (!strcmp(it->string, "cmd") || !strcmp(it->string, "id")) continue;   /* protocol fields */
        if (strstr(it->string, "_upsert") || strstr(it->string, "_remove")) continue;
        cJSON_DeleteItemFromObject(j, it->string);
        cJSON_AddItemToObject(j, it->string, cJSON_Duplicate(it, true));
    }
    apply_entry_edits(j, part);
    const char *e = cfg_set_json(j, save);
    cJSON_Delete(j);
    return e;
}

/* New parameters for one module (same id + type): checked against the whole
 * preset, saved, and only that module restarts (mod_replace). */
const char *cfg_module_set(const char *id, cJSON *params)
{
    if (!cJSON_IsObject(params)) return "params: object";
    cJSON *j = cfg_json();
    cJSON *mods = cJSON_GetObjectItem(j, "modules"), *m = NULL, *it;
    int idx = 0, found = -1;
    cJSON_ArrayForEach(it, mods) {
        cJSON *mid = cJSON_GetObjectItem(it, "id");
        if (cJSON_IsString(mid) && !strcmp(mid->valuestring, id)) { m = it; found = idx; }
        idx++;
    }
    if (!m) { cJSON_Delete(j); return "no such module"; }
    cJSON_ArrayForEach(it, params) {
        if (!strcmp(it->string, "id") || !strcmp(it->string, "type")) continue;   /* identity stays */
        cJSON_DeleteItemFromObject(m, it->string);
        if (!cJSON_IsNull(it)) cJSON_AddItemToObject(m, it->string, cJSON_Duplicate(it, true));
    }
    /* the whole preset must still be valid */
    cfg_t *c = calloc(1, sizeof(cfg_t));
    if (!c) { cJSON_Delete(j); return "no memory"; }
    const char *e = parse(j, c);
    free_cfg(c);
    if (e) { cJSON_Delete(j); return e; }
    char *txt = cJSON_PrintUnformatted(j);
    esp_err_t se = txt ? store_save(txt, strlen(txt)) : ESP_ERR_NO_MEM;
    free(txt);
    if (se != ESP_OK) { cJSON_Delete(j); FAIL("saving failed: %s", esp_err_to_name(se)); }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON_Delete(s_json);
    s_json = j;
    parts_update();
    xSemaphoreGive(s_lock);
    mod_replace(found, cJSON_Duplicate(m, true));
    return NULL;
}

uint32_t cfg_rev(void) { return s_rev; }
const char *cfg_name(void) { return s_name; }

cJSON *cfg_json(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON *j = s_json ? cJSON_Duplicate(s_json, true) : cJSON_CreateObject();
    xSemaphoreGive(s_lock);
    return j;
}

void cfg_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    io_init();
    mod_init();
    sig_init();
    fx_init();
    size_t len = 0;
    char *txt = store_load(&len);
    cJSON *j = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    const char *e = j ? cfg_set_json(j, false) : "no preset stored";
    if (e) {
        ESP_LOGW(TAG, "%s", e);
        cJSON_Delete(j);
        j = NULL;
        /* 1. this board ran pump_controller / zap_wizzarding: take its settings over */
        uint8_t manual[8];
        bool zap = false;
        cJSON *mig = migrate_old_settings(manual, &zap);
        if (mig) {
            if (zap) migrate_seed_channels(manual);
            e = cfg_set_json(mig, true);
            if (e) ESP_LOGE(TAG, "taking over the old settings failed: %s", e);
            cJSON_Delete(mig);
        }
        /* 2. a preset built into this program (exported from the app), 3. the bare default */
        if (e) {
            extern const char preset_json_start[] asm("_binary_preset_json_start");
            j = cJSON_Parse(preset_json_start);   /* text file: NUL-terminated */
            if (j && cJSON_GetArraySize(j) > 0) {
                e = cfg_set_json(j, true);
                if (e) ESP_LOGE(TAG, "built-in preset: %s", e);
                else ESP_LOGI(TAG, "started with the program's built-in preset");
            }
            cJSON_Delete(j);
            j = NULL;
        }
        if (e) {
            j = default_preset();
            e = cfg_set_json(j, false);
            if (e) ESP_LOGE(TAG, "default preset: %s", e);
        }
    }
    cJSON_Delete(j);
}
