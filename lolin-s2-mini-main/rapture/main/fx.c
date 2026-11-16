#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "health.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "font.h"
#include "fx.h"
#include "io.h"
#include "sig.h"

static const char *TAG = "fx";

/* 100 frames a second: a rainbow moves in small steps (at 30 ms a hue jumped 3 of 256
 * per frame and looked choppy). Effects follow the clock, not the frame count, so their
 * speed does not change. A long strip is slower anyway: ~30 us per LED on the wire. */
#define FRAME_MS 10

typedef struct {
    int      pin;            /* index in cfg.pins, -1 = unused */
    uint16_t n;
    uint8_t  w, h;
    bool     serpentine;
    uint8_t *buf;            /* n*3, composed frame (before brightness) */
    uint8_t *sent;           /* n*3, last frame written to the LEDs */
    uint8_t *heat;           /* fire state, n */
    /* live layers */
    bool     live_on;
    fx_t     live;
    uint16_t live_from, live_len;
    int64_t  live_until;     /* 0 = forever */
    uint8_t *px;             /* n*3 live pixels */
    uint8_t *px_mask;        /* n, 1 = set */
    bool     px_on;
    int64_t  px_until;
} strip_t;

static SemaphoreHandle_t s_lock;
static const cfg_t *s_cfg;
static strip_t s_strip[CFG_MAX_STRIPS];

/* ------------------------------------------------------------------ color helpers */

static inline uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) { return (uint32_t)r << 16 | (uint32_t)g << 8 | b; }

static uint32_t scale(uint32_t c, float k)
{
    if (k <= 0) return 0;
    if (k >= 1) return c;
    return rgb((uint8_t)(((c >> 16) & 0xFF) * k), (uint8_t)(((c >> 8) & 0xFF) * k), (uint8_t)((c & 0xFF) * k));
}

static uint32_t lerp(uint32_t a, uint32_t b, float t)
{
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    return rgb((uint8_t)(ar + (br - ar) * t), (uint8_t)(ag + (bg - ag) * t), (uint8_t)(ab + (bb - ab) * t));
}

static uint32_t hsv(uint8_t h, uint8_t s, uint8_t v)
{
    uint8_t region = h / 43, rem = (uint8_t)((h - region * 43) * 6);
    uint8_t p = (uint8_t)((v * (255 - s)) >> 8), q = (uint8_t)((v * (255 - ((s * rem) >> 8))) >> 8),
            t = (uint8_t)((v * (255 - ((s * (255 - rem)) >> 8))) >> 8);
    switch (region) {
    case 0: return rgb(v, t, p);
    case 1: return rgb(q, v, p);
    case 2: return rgb(p, v, t);
    case 3: return rgb(p, q, v);
    case 4: return rgb(t, p, v);
    default: return rgb(v, p, q);
    }
}

/* Rainbow hue 0..65535 -> red -> green -> blue -> red, as the classic NeoPixel wheel():
 * one channel rises while another falls, so r+g+b stays 255 and every hue is equally
 * bright (hsv() makes yellow, cyan and magenta twice as bright: bands on a matrix).
 * The 16-bit hue keeps 765 distinct colors (hsv() with an 8-bit hue has ~250). */
static uint32_t wheel(uint16_t h)
{
    uint32_t x = (uint32_t)h * 765 >> 16;          /* 0..764 */
    uint8_t f = (uint8_t)(x % 255), g = (uint8_t)(255 - f);
    switch (x / 255) {
    case 0: return rgb(g, f, 0);
    case 1: return rgb(0, g, f);
    default: return rgb(f, 0, g);
    }
}

static uint32_t heat_color(uint8_t t)   /* black -> red -> yellow -> white */
{
    uint8_t t192 = (uint8_t)((t * 191) / 255), ramp = (uint8_t)((t192 & 0x3F) << 2);
    if (t192 > 0x80) return rgb(255, 255, ramp);
    if (t192 > 0x40) return rgb(255, ramp, 0);
    return rgb(ramp, 0, 0);
}

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}

static float frac01(float v, float lo, float hi)
{
    if (hi == lo) return v >= hi ? 1 : 0;
    float f = (v - lo) / (hi - lo);
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

/* ------------------------------------------------------------------ painting */

typedef struct {
    strip_t *st;
    int from, len;
    bool twod;               /* the segment is the whole matrix */
    float value, vmin, vmax;
    uint8_t decimals;
    float bright;            /* layer brightness 0..1 */
} ctx_t;

static void put(ctx_t *c, int i, uint32_t col)
{
    if (i < 0 || i >= c->len) return;
    if (!col) return;        /* black = transparent */
    col = scale(col, c->bright);
    uint8_t *p = c->st->buf + (size_t)(c->from + i) * 3;
    p[0] = (col >> 16) & 0xFF;
    p[1] = (col >> 8) & 0xFF;
    p[2] = col & 0xFF;
}

static int xy(const strip_t *s, int x, int y)
{
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return -1;
    if (s->serpentine && (y & 1)) x = s->w - 1 - x;
    return y * s->w + x;
}

static void put_xy(ctx_t *c, int x, int y, uint32_t col)
{
    int i = xy(c->st, x, y);
    if (i >= 0) put(c, i, col);
}

static void draw_text(ctx_t *c, const fx_t *f, const char *text, uint32_t t, float sp)
{
    strip_t *s = c->st;
    int cols = 0;
    for (const char *p = text; font_next(&p);) cols += 6;
    if (!cols) return;
    int y0 = s->h > 8 ? (s->h - 8) / 2 : 0;
    int off;
    if (cols - 1 <= s->w) {
        off = -(s->w - cols + 1) / 2;   /* fits: centered, no scrolling */
    } else {
        int span = cols + s->w;
        off = (int)((uint32_t)(t * sp / 60) % (uint32_t)span) - s->w;
    }
    int x = -off;
    for (const char *p = text;;) {
        uint32_t cp = font_next(&p);
        if (!cp) break;
        const uint8_t *g = font_glyph(cp);
        for (int col = 0; col < 5; col++, x++) {
            if (x < 0 || x >= s->w) continue;
            for (int row = 0; row < 8; row++) {
                bool lit = (g[col] >> row) & 1;
                put_xy(c, x, y0 + row, lit ? f->color : f->color3);
            }
        }
        if (x >= 0 && x < s->w) for (int row = 0; row < 8; row++) put_xy(c, x, y0 + row, f->color3);
        x++;
        if (x >= s->w) break;
    }
}

static void draw_image(ctx_t *c, const fx_t *f, uint32_t t)
{
    const cfg_t *cfg = s_cfg;
    int n = 0;
    while (n < FX_MAX_FRAMES && f->frames[n] >= 0) n++;
    if (!n || !cfg) return;
    int k = f->frames[(t / (f->frame_ms ? f->frame_ms : 300)) % n];
    if (k >= cfg->nimages) return;
    const img_t *im = &cfg->images[k];
    for (int y = 0; y < im->h; y++) {
        for (int x = 0; x < im->w; x++) {
            const uint8_t *p = im->px + ((size_t)y * im->w + x) * 3;
            uint32_t col = rgb(p[0], p[1], p[2]);
            if (c->twod) put_xy(c, x, y, col);
            else put(c, y * im->w + x, col);
        }
    }
}

static void paint(ctx_t *c, const fx_t *f, uint32_t t)
{
    strip_t *s = c->st;
    int len = c->len;
    float sp = f->speed / 128.0f;
    if (f->brightness) c->bright *= f->brightness / 255.0f;
    switch (f->type) {
    case FX_NONE:
        break;
    case FX_SOLID:
        for (int i = 0; i < len; i++) put(c, i, f->color);
        break;
    case FX_BLINK: {
        uint32_t per = (uint32_t)(1000 / sp);
        uint32_t col = (t % per) < per / 2 ? f->color : f->color3;
        for (int i = 0; i < len; i++) put(c, i, col);
        break;
    }
    case FX_BREATHE: {
        float k = (1 - cosf(2 * (float)M_PI * t * sp / 3000.0f)) / 2;
        for (int i = 0; i < len; i++) put(c, i, lerp(f->color3, f->color, k));
        break;
    }
    case FX_RAINBOW: {
        uint32_t col = wheel((uint16_t)((uint64_t)t * f->speed / 10));
        for (int i = 0; i < len; i++) put(c, i, col);
        break;
    }
    case FX_RAINBOW_CYCLE:
    {
        uint32_t base = (uint32_t)((uint64_t)t * f->speed / 5);  /* as before: t*sp/10 of 256 = t*speed/5 of 65536 */
        for (int i = 0; i < len; i++) put(c, i, wheel((uint16_t)(base + (uint32_t)i * 65536u / len)));
    }
        break;
    case FX_CHASE: {
        int shift = (int)(t * sp / 100);
        for (int i = 0; i < len; i++) put(c, i, ((i + shift) % 3) == 0 ? f->color : f->color3);
        break;
    }
    case FX_COMET:
    case FX_SCANNER: {
        int tail = 1 + f->intensity / 16;
        float pos;
        if (f->type == FX_COMET) {
            pos = fmodf(t * sp * len / 2000.0f, (float)len);
        } else {
            float ph = fmodf(t * sp * len / 2000.0f, (float)(2 * len));
            pos = ph < len ? ph : 2 * len - ph;
        }
        for (int i = 0; i < len; i++) {
            float d = f->type == FX_COMET ? fmodf(pos - i + len, (float)len) : fabsf(pos - i);
            if (d < tail) put(c, i, scale(f->color, 1 - d / tail));
            else put(c, i, f->color3);
        }
        break;
    }
    case FX_SPARKLE: {
        uint32_t slot = (uint32_t)(t * sp / 60);
        for (int i = 0; i < len; i++) {
            bool on = (hash32((uint32_t)i * 7919u + slot * 104729u) & 0xFF) < f->intensity / 4;
            put(c, i, on ? f->color : f->color3);
        }
        break;
    }
    case FX_TWINKLE:
        for (int i = 0; i < len; i++) {
            float ph = (hash32((uint32_t)i) & 0xFFFF) / 65536.0f;
            float k = sinf(2 * (float)M_PI * (t * sp / 4000.0f + ph));
            k = k > 0 ? k * k * k : 0;
            uint32_t base = (hash32((uint32_t)i + 77) & 1) ? f->color : f->color2;
            put(c, i, k > 0.02f ? scale(base, k) : f->color3);
        }
        break;
    case FX_FIRE: {
        uint8_t *heat = s->heat;
        int cooling = 55, sparking = f->intensity / 2 + 30;
        if (c->twod) {
            for (int x = 0; x < s->w; x++) {
                uint8_t *h = heat + x * s->h;
                for (int y = 0; y < s->h; y++) {
                    int cool = (int)(esp_random() % ((cooling * 10) / s->h + 2));
                    h[y] = h[y] > cool ? h[y] - cool : 0;
                }
                for (int y = s->h - 1; y >= 2; y--) h[y] = (uint8_t)((h[y - 1] + h[y - 2] * 2) / 3);
                if ((int)(esp_random() % 255) < sparking) {
                    int v = h[0] + 160 + (int)(esp_random() % 95);
                    h[0] = (uint8_t)(v > 255 ? 255 : v);
                }
                for (int y = 0; y < s->h; y++) put_xy(c, x, s->h - 1 - y, heat_color(h[y]));
            }
        } else {
            uint8_t *h = heat + c->from;
            for (int i = 0; i < len; i++) {
                int cool = (int)(esp_random() % ((cooling * 10) / len + 2));
                h[i] = h[i] > cool ? h[i] - cool : 0;
            }
            for (int i = len - 1; i >= 2; i--) h[i] = (uint8_t)((h[i - 1] + h[i - 2] * 2) / 3);
            if ((int)(esp_random() % 255) < sparking) {
                int y = (int)(esp_random() % (len < 7 ? len : 7));
                int v = h[y] + 160 + (int)(esp_random() % 95);
                h[y] = (uint8_t)(v > 255 ? 255 : v);
            }
            for (int i = 0; i < len; i++) put(c, i, heat_color(h[i]));
        }
        break;
    }
    case FX_GRADIENT: {
        float shift = f->speed > 128 ? t * (f->speed - 128) / 128.0f / 1000.0f : 0;
        for (int i = 0; i < len; i++) {
            float k = fmodf((float)i / (len > 1 ? len - 1 : 1) + shift, 2.0f);
            put(c, i, lerp(f->color, f->color2, k > 1 ? 2 - k : k));
        }
        break;
    }
    case FX_WIPE: {
        int step = (int)((uint32_t)(t * sp * len / 2000) % (uint32_t)(2 * len));
        for (int i = 0; i < len; i++) put(c, i, (step < len ? i <= step : i > step - len) ? f->color : f->color3);
        break;
    }
    case FX_PLASMA: {
        float tt = t * sp / 1000.0f;
        if (c->twod) {
            for (int y = 0; y < s->h; y++) {
                for (int x = 0; x < s->w; x++) {
                    float v = sinf(x / 2.0f + tt) + sinf(y / 2.0f + tt * 1.3f) + sinf((x + y) / 3.0f + tt * 0.7f);
                    put_xy(c, x, y, hsv((uint8_t)((v + 3) * 42), 255, 255));
                }
            }
        } else {
            for (int i = 0; i < len; i++) {
                float v = sinf(i / 3.0f + tt) + sinf(i / 5.0f - tt * 1.3f);
                put(c, i, hsv((uint8_t)((v + 2) * 64), 255, 255));
            }
        }
        break;
    }
    case FX_RAIN: {
        if (c->twod) {
            int tail = 2 + f->intensity / 64;
            for (int x = 0; x < s->w; x++) {
                uint32_t hx = hash32((uint32_t)x * 131u);
                int cycle = s->h + tail + (int)(hx % 6);
                int head = (int)(((uint32_t)(t * sp / 90) + hx) % (uint32_t)cycle);
                for (int y = 0; y < s->h; y++) {
                    int d = head - y;
                    if (d == 0) put_xy(c, x, y, f->color2 ? f->color2 : 0xC0FFC0);
                    else if (d > 0 && d <= tail) put_xy(c, x, y, scale(f->color, 1 - (float)d / (tail + 1)));
                    else put_xy(c, x, y, f->color3);
                }
            }
        } else {
            for (int i = 0; i < len; i++) {
                uint32_t hx = hash32((uint32_t)i * 97u);
                float k = fmodf(t * sp / 1500.0f + (hx & 0xFF) / 255.0f, 1.0f);
                put(c, i, k < 0.15f ? scale(f->color, 1 - k / 0.15f) : f->color3);
            }
        }
        break;
    }
    case FX_BAR: {
        float v = f->sig >= 0 ? sig_value(f->sig) : c->value;
        float lo = f->sig >= 0 ? f->vmin : c->vmin, hi = f->sig >= 0 ? f->vmax : c->vmax;
        float fr = frac01(v, lo, hi);
        if (c->twod) {
            float lit = fr * s->w;
            for (int x = 0; x < s->w; x++) {
                uint32_t col = lerp(f->color, f->color2, (float)x / (s->w > 1 ? s->w - 1 : 1));
                float k = lit - x;
                for (int y = 0; y < s->h; y++) put_xy(c, x, y, k >= 1 ? col : k > 0 ? scale(col, k) : f->color3);
            }
        } else {
            float lit = fr * len;
            for (int i = 0; i < len; i++) {
                uint32_t col = lerp(f->color, f->color2, (float)i / (len > 1 ? len - 1 : 1));
                float k = lit - i;
                put(c, i, k >= 1 ? col : k > 0 ? scale(col, k) : f->color3);
            }
        }
        break;
    }
    case FX_LEVEL_COLOR: {
        float v = f->sig >= 0 ? sig_value(f->sig) : c->value;
        float lo = f->sig >= 0 ? f->vmin : c->vmin, hi = f->sig >= 0 ? f->vmax : c->vmax;
        uint32_t col = lerp(f->color, f->color2, frac01(v, lo, hi));
        for (int i = 0; i < len; i++) put(c, i, col);
        break;
    }
    case FX_TEXT: {
        if (!c->twod) break;
        char buf[72];
        const char *txt = f->text;
        if (!txt[0]) {   /* the value as digits */
            float v = f->sig >= 0 ? sig_value(f->sig) : c->value;
            snprintf(buf, sizeof(buf), "%.*f", c->decimals, v);
            txt = buf;
        }
        draw_text(c, f, txt, t, sp);
        break;
    }
    case FX_IMAGE:
        draw_image(c, f, t);
        break;
    default:
        break;
    }
}

void fx_single(const fx_t *f, uint32_t t, float value, uint32_t *col, float *level)
{
    float sp = f->speed / 128.0f;
    *col = f->color;
    *level = 1;
    switch (f->type) {
    case FX_NONE: *level = 0; break;
    case FX_BLINK: {
        uint32_t per = (uint32_t)(1000 / sp);
        if ((t % per) >= per / 2) { *col = f->color3; *level = f->color3 ? 1 : 0; }
        break;
    }
    case FX_BREATHE: *level = (1 - cosf(2 * (float)M_PI * t * sp / 3000.0f)) / 2; break;
    case FX_RAINBOW: case FX_RAINBOW_CYCLE: case FX_PLASMA: *col = wheel((uint16_t)((uint64_t)t * f->speed / 10)); break;
    case FX_SPARKLE: case FX_TWINKLE: *level = (hash32(t / 60) & 0xFF) < f->intensity / 3 ? 1 : 0.15f; break;
    case FX_FIRE: *col = heat_color((uint8_t)(150 + esp_random() % 100)); break;
    case FX_LEVEL_COLOR: case FX_BAR: {
        float fr = frac01(f->sig >= 0 ? sig_value(f->sig) : value, f->vmin, f->vmax);
        *col = lerp(f->color, f->color2, fr);
        if (f->type == FX_BAR) *level = fr;
        break;
    }
    default: break;
    }
    if (f->brightness) *level *= f->brightness / 255.0f;
}

/* ------------------------------------------------------------------ frame */

static void render(strip_t *s, const pin_cfg_t *pc, uint32_t t, int64_t now)
{
    memset(s->buf, 0, (size_t)s->n * 3);
    ctx_t c = {.st = s, .from = 0, .len = s->n, .twod = s->w && s->h, .bright = 1, .vmax = 100};
    if (pc->fx.type != FX_NONE) paint(&c, &pc->fx, t);

    const cfg_t *cfg = s_cfg;
    for (int i = 0; i < cfg->nsignals; i++) {
        const sig_cfg_t *sg = &cfg->signals[i];
        for (int b = 0; b < sg->nbind; b++) {
            const bind_t *bd = &sg->bind[b];
            if (bd->pin != s->pin) continue;
            bool on = sig_on(i) ^ bd->inv;
            fx_t solid = {.type = FX_SOLID, .color = on ? bd->color : bd->color_off, .sig = -1};
            const fx_t *f = on ? (bd->has_fx ? &bd->fx : &solid) : (bd->has_fx_off ? &bd->fx_off : &solid);
            ctx_t cc = {.st = s, .from = bd->seg_len ? bd->seg_from : 0, .len = bd->seg_len ? bd->seg_len : s->n,
                        .value = sig_value(i), .vmin = bd->vmin, .vmax = bd->vmax, .decimals = sg->decimals, .bright = 1};
            cc.twod = c.twod && cc.from == 0 && cc.len == s->n;
            paint(&cc, f, t);
        }
    }
    if (s->live_on) {
        if (s->live_until && now > s->live_until) {
            s->live_on = false;
        } else {
            ctx_t cc = {.st = s, .from = s->live_from, .len = s->live_len, .bright = 1, .vmax = 100, .decimals = 1};
            cc.twod = c.twod && cc.from == 0 && cc.len == s->n;
            paint(&cc, &s->live, t);
        }
    }
    if (s->px_on) {
        if (s->px_until && now > s->px_until) {
            s->px_on = false;
        } else {
            for (int i = 0; i < s->n; i++) {
                if (s->px_mask[i]) memcpy(s->buf + (size_t)i * 3, s->px + (size_t)i * 3, 3);
            }
        }
    }
}

static void show(strip_t *s, const pin_cfg_t *pc)
{
    led_strip_handle_t h = io_strip(s->pin);
    if (!h) return;
    uint8_t out[3];
    bool changed = false;
    uint16_t br = pc->brightness;
    for (int i = 0; i < s->n; i++) {
        const uint8_t *p = s->buf + (size_t)i * 3;
        for (int k = 0; k < 3; k++) out[k] = (uint8_t)((p[k] * br + 127) / 255);
        uint8_t *was = s->sent + (size_t)i * 3;
        if (!memcmp(was, out, 3)) continue;
        memcpy(was, out, 3);
        changed = true;
        /* color order on the wire: the preset's "GRB" etc., the driver sends r, g, b as given */
        uint8_t w[3];
        for (int k = 0; k < 3; k++) {
            char ch = pc->order[k];
            w[k] = ch == 'R' || ch == 'r' ? out[0] : ch == 'G' || ch == 'g' ? out[1] : out[2];
        }
        led_strip_set_pixel(h, (uint32_t)i, w[0], w[1], w[2]);
    }
    if (changed) led_strip_refresh(h);
}

static void fx_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    while (1) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(FRAME_MS));
        health_beat(HB_FX);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int64_t now = esp_timer_get_time();
        uint32_t t = (uint32_t)(now / 1000);
        for (int k = 0; s_cfg && k < CFG_MAX_STRIPS; k++) {
            strip_t *s = &s_strip[k];
            if (s->pin < 0) continue;
            const pin_cfg_t *pc = &s_cfg->pins[s->pin];
            render(s, pc, t, now);
            show(s, pc);
        }
        xSemaphoreGive(s_lock);
    }
}

/* ------------------------------------------------------------------ setup */

static void free_strip(strip_t *s)
{
    free(s->buf);
    free(s->sent);
    free(s->heat);
    free(s->px);
    free(s->px_mask);
    memset(s, 0, sizeof(*s));
    s->pin = -1;
}

void fx_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    for (int k = 0; k < CFG_MAX_STRIPS; k++) s_strip[k].pin = -1;
    xTaskCreate(fx_task, "fx", 4096, NULL, 4, NULL);
}

void fx_pause(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }

void fx_apply(const cfg_t *c)
{
    for (int k = 0; k < CFG_MAX_STRIPS; k++) free_strip(&s_strip[k]);
    s_cfg = c;
    int k = 0;
    for (int i = 0; i < c->npins && k < CFG_MAX_STRIPS; i++) {
        const pin_cfg_t *p = &c->pins[i];
        if (p->type != PIN_WS2812) continue;
        strip_t *s = &s_strip[k++];
        s->pin = i;
        s->n = p->count;
        s->w = p->width;
        s->h = p->height;
        s->serpentine = p->serpentine;
        s->buf = calloc(s->n, 3);
        s->sent = malloc((size_t)s->n * 3);
        s->heat = calloc(s->n, 1);
        s->px = calloc(s->n, 3);
        s->px_mask = calloc(s->n, 1);
        if (!s->buf || !s->sent || !s->heat || !s->px || !s->px_mask) {
            ESP_LOGE(TAG, "no memory for the strip on GPIO%d", p->gpio[0]);
            free_strip(s);
            continue;
        }
        memset(s->sent, 0xFF, (size_t)s->n * 3);   /* force the first refresh */
    }
    xSemaphoreGive(s_lock);
}

static strip_t *find(int pin)
{
    for (int k = 0; k < CFG_MAX_STRIPS; k++) {
        if (s_strip[k].pin == pin && pin >= 0) return &s_strip[k];
    }
    return NULL;
}

const char *fx_live(int pin, const fx_t *f, int from, int len, uint32_t hold_ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strip_t *s = find(pin);
    const char *e = NULL;
    if (!s) e = "not a LED strip";
    else if (from < 0 || from >= s->n) e = "segment outside the strip";
    else {
        if (len <= 0 || from + len > s->n) len = s->n - from;
        s->live = *f;
        s->live_from = (uint16_t)from;
        s->live_len = (uint16_t)len;
        s->live_until = hold_ms ? esp_timer_get_time() + (int64_t)hold_ms * 1000 : 0;
        s->live_on = f->type != FX_NONE;
    }
    xSemaphoreGive(s_lock);
    return e;
}

const char *fx_pixels(int pin, int from, const uint8_t *px, size_t count, uint32_t hold_ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strip_t *s = find(pin);
    const char *e = NULL;
    if (!s) e = "not a LED strip";
    else if (from < 0 || from + (int)count > s->n) e = "pixels outside the strip";
    else {
        for (size_t i = 0; i < count; i++) {
            const uint8_t *p = px + i * 3;
            memcpy(s->px + (size_t)(from + i) * 3, p, 3);
            s->px_mask[from + i] = (p[0] | p[1] | p[2]) ? 1 : 0;   /* black = transparent */
        }
        s->px_on = true;
        s->px_until = hold_ms ? esp_timer_get_time() + (int64_t)hold_ms * 1000 : 0;
    }
    xSemaphoreGive(s_lock);
    return e;
}

const char *fx_clear(int pin)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strip_t *s = find(pin);
    if (s) {
        s->live_on = false;
        s->px_on = false;
        memset(s->px_mask, 0, s->n);
    }
    xSemaphoreGive(s_lock);
    return s ? NULL : "not a LED strip";
}

cJSON *fx_frame_json(int pin)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strip_t *s = find(pin);
    cJSON *o = NULL;
    if (s) {
        o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "count", s->n);
        cJSON_AddNumberToObject(o, "width", s->w);
        cJSON_AddNumberToObject(o, "height", s->h);
        cJSON_AddBoolToObject(o, "serpentine", s->serpentine);
        cJSON_AddBoolToObject(o, "live", s->live_on || s->px_on);
        char *hex = malloc((size_t)s->n * 6 + 1);
        if (hex) {
            static const char d[] = "0123456789abcdef";
            for (int i = 0; i < s->n * 3; i++) {
                hex[2 * i] = d[s->buf[i] >> 4];
                hex[2 * i + 1] = d[s->buf[i] & 15];
            }
            hex[s->n * 6] = 0;
            cJSON_AddStringToObject(o, "px", hex);
            free(hex);
        }
    }
    xSemaphoreGive(s_lock);
    return o;
}

cJSON *fx_list_json(void)
{
    cJSON *a = cJSON_CreateArray();
    for (int t = 0; t < FX_COUNT; t++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "fx", fx_type_str(t));
        cJSON_AddBoolToObject(o, "matrix", t == FX_TEXT);
        cJSON_AddBoolToObject(o, "value", t == FX_BAR || t == FX_LEVEL_COLOR || t == FX_TEXT);
        cJSON_AddItemToArray(a, o);
    }
    return a;
}
