/*
 * "lcd": character LCD on an HD44780 controller (1602, 2004, ...), 4-bit parallel
 * bus: RS, E, D4-D7 (+ RW held low, + backlight). Write-only, no busy flag.
 *
 * Content:
 *   "screen" - the same lines as the OLED (name, signals marked "show", Wi-Fi,
 *              IP, time), pages of `rows` lines flip every page_s seconds;
 *   "lines"  - own text lines with placeholders: {id} = a signal's value with
 *              its unit (on/off ones: ON / off), {time} 12:34:56, {hm} 12:34,
 *              {date} 31.12.26, {ip}, {name} (the board).
 * The stock HD44780 font (ROM A00) has no Cyrillic: Russian text is shown in
 * Latin letters (Насос -> Nasos).
 *
 * Runs in the signal task's 10 ms tick: the text is rebuilt every 500 ms and at
 * most one changed row is written per tick (~1 ms), so nothing waits long.
 * GPIO0 may be used here (ESP32 boards often have the LCD's E on it).
 *
 * Backlight: PWM on `bl`; with "dim" (default) it follows the OLED's brightness:
 * full after a wake, fading to the screen's dim_level over dim_s (set_display),
 * off when the screen sleeps. Without a free PWM channel it is plain on/off.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "board.h"
#include "clock.h"
#include "display.h"
#include "io.h"
#include "mod_drv.h"
#include "net.h"
#include "settings.h"
#include "sig.h"

#define MAXR 4
#define MAXC 40

typedef struct {
    int rs, en, d[4], rw, bl;
    int rows, cols;
    bool screen;            /* content: the OLED's lines */
    bool backlight;
    bool dim;               /* the backlight follows the OLED's dimming */
    int bl_ch, bl_duty;     /* PWM channel (-1 = plain GPIO), duty now (0..1023) */
    int page_ms, page, pages, page_t;
    int build_t, row_next;
    char want[MAXR][MAXC], shown[MAXR][MAXC];
    char tpl[MAXR][96];     /* "lines": the template of each row */
    char msg[MAXR * MAXC + 4];
    int msg_ms;             /* > 0: the message covers the screen */
} lcd_t;

static const drv_out_t LCD_OUTS[] = {{"page", 1}, {"backlight", 0}, {NULL, 0}};
static const char *const PIN_KEYS[] = {"rs", "en", "d4", "d5", "d6", "d7", "rw", "bl"};

/* GPIO param; unlike drv_gpio() 0 is a pin here, not "none" */
static int pin_of(const mod_cfg_t *m, const char *k)
{
    cJSON *v = cJSON_GetObjectItem(m->p, k);
    return cJSON_IsNumber(v) && v->valuedouble >= 0 ? (int)v->valuedouble : -1;
}

/* ------------------------------------------------------------------ bus */

static void pulse(lcd_t *s)
{
    gpio_set_level(s->en, 1);
    esp_rom_delay_us(1);
    gpio_set_level(s->en, 0);
    esp_rom_delay_us(1);
}

static void nibble(lcd_t *s, uint8_t v)
{
    for (int i = 0; i < 4; i++) gpio_set_level(s->d[i], (v >> i) & 1);
    pulse(s);
}

static void put(lcd_t *s, uint8_t v, bool data)
{
    gpio_set_level(s->rs, data);
    nibble(s, v >> 4);
    nibble(s, v & 0x0F);
    esp_rom_delay_us(45);   /* every command but clear / home takes 37 us */
}

static void goto_rc(lcd_t *s, int r, int c)
{
    static const uint8_t base[MAXR] = {0x00, 0x40, 0x00, 0x40};
    uint8_t a = (uint8_t)(base[r] + (r >= 2 ? s->cols : 0) + c);
    put(s, 0x80 | a, false);
}

static void lcd_init(lcd_t *s)
{
    gpio_set_level(s->rs, 0);
    gpio_set_level(s->en, 0);
    esp_rom_delay_us(50000);   /* > 40 ms after power-up */
    /* 8-bit mode three times, then 4-bit: works from any state the LCD is in */
    nibble(s, 0x3); esp_rom_delay_us(4500);
    nibble(s, 0x3); esp_rom_delay_us(150);
    nibble(s, 0x3); esp_rom_delay_us(150);
    nibble(s, 0x2); esp_rom_delay_us(150);
    put(s, s->rows > 1 ? 0x28 : 0x20, false);   /* 4-bit, lines, 5x8 */
    put(s, 0x08, false);                        /* display off */
    put(s, 0x01, false);                        /* clear */
    esp_rom_delay_us(2000);
    put(s, 0x06, false);                        /* cursor moves right */
    put(s, 0x0C, false);                        /* display on, no cursor */
    memset(s->shown, ' ', sizeof(s->shown));
}

static void set_backlight(lcd_t *s, bool on)
{
    s->backlight = on;
    if (s->bl >= 0 && s->bl_ch < 0) gpio_set_level(s->bl, on);
}

/* PWM backlight: on/off and the screen's fade */
static void backlight_pwm(lcd_t *s)
{
    if (s->bl_ch < 0) return;
    float b = !s->backlight ? 0 : s->dim ? display_brightness() : 1;
    int duty = (int)(b * 1023 + 0.5f);
    if (duty == s->bl_duty) return;
    s->bl_duty = duty;
    io_ledc_write(s->bl_ch, (uint32_t)duty);
}

/* ------------------------------------------------------------------ text */

/* one UTF-8 character -> LCD ROM A00 characters (Cyrillic in Latin letters) */
static const char *const CYR[64] = {
    "A", "B", "V", "G", "D", "E", "Zh", "Z", "I", "J", "K", "L", "M", "N", "O", "P",
    "R", "S", "T", "U", "F", "H", "C", "Ch", "Sh", "Sch", "\"", "Y", "'", "E", "Yu", "Ya",
    "a", "b", "v", "g", "d", "e", "zh", "z", "i", "j", "k", "l", "m", "n", "o", "p",
    "r", "s", "t", "u", "f", "h", "c", "ch", "sh", "sch", "\"", "y", "'", "e", "yu", "ya",
};

/* UTF-8 text -> a row of exactly `cols` LCD characters */
static void to_row(char *dst, int cols, const char *src)
{
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && *p != '\n' && o < cols;) {
        unsigned cp;
        int n;
        if (*p < 0x80) { cp = *p; n = 1; }
        else if ((*p & 0xE0) == 0xC0 && p[1]) { cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu); n = 2; }
        else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) { cp = ((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu); n = 3; }
        else { cp = '?'; n = 1; while (p[n] && (p[n] & 0xC0) == 0x80) n++; }
        p += n;
        const char *rep = NULL;
        char one[2] = {0, 0};
        if (cp >= 0x410 && cp <= 0x44F) rep = CYR[cp - 0x410];
        else if (cp == 0x401) rep = "E";
        else if (cp == 0x451) rep = "e";
        else if (cp == 0xB0) { one[0] = (char)0xDF; rep = one; }   /* degree sign in ROM A00 */
        else if (cp == 0xB7 || cp == 0x2022) rep = ".";
        else if (cp == 0x2192) { one[0] = (char)0x7E; rep = one; }  /* arrow right */
        else if (cp >= 0x20 && cp < 0x7F) { one[0] = (char)cp; rep = one; }
        else rep = "?";
        for (; *rep && o < cols; rep++) dst[o++] = *rep;
    }
    while (o < cols) dst[o++] = ' ';
}

static void value_text(char *out, size_t size, int si)
{
    const cfg_t *c = cfg_get();
    if (!c || si < 0 || si >= c->nsignals) { snprintf(out, size, "?"); return; }
    const sig_cfg_t *sg = &c->signals[si];
    if (sg->is_value) snprintf(out, size, "%.*f%s", sg->decimals > 3 ? 3 : sg->decimals, sig_value(si), sg->unit);
    else snprintf(out, size, "%s", sig_on(si) ? "ON" : "off");
}

/* one template line: {id} {time} {hm} {date} {ip} {name} */
static void expand(char *out, size_t size, const char *tpl)
{
    size_t o = 0;
    out[0] = 0;
    while (tpl && *tpl && o + 1 < size) {
        const char *close = *tpl == '{' ? strchr(tpl, '}') : NULL;
        if (!close || close - tpl > 33) { out[o++] = *tpl++; out[o] = 0; continue; }
        char key[33];
        memcpy(key, tpl + 1, (size_t)(close - tpl - 1));
        key[close - tpl - 1] = 0;
        tpl = close + 1;
        char v[48] = "";
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        if (!strcmp(key, "time")) { if (clock_valid()) strftime(v, sizeof(v), "%H:%M:%S", &tm); else strcpy(v, "--:--:--"); }
        else if (!strcmp(key, "hm")) { if (clock_valid()) strftime(v, sizeof(v), "%H:%M", &tm); else strcpy(v, "--:--"); }
        else if (!strcmp(key, "date")) { if (clock_valid()) strftime(v, sizeof(v), "%d.%m.%y", &tm); else strcpy(v, "--.--.--"); }
        else if (!strcmp(key, "ip")) { net_info_t ni; net_get_info(&ni); snprintf(v, sizeof(v), "%s", ni.sta_connected ? ni.sta_ip : "--"); }
        else if (!strcmp(key, "name")) snprintf(v, sizeof(v), "%s", settings_get()->name);
        else {
            const cfg_t *c = cfg_get();
            int si = -1;
            for (int i = 0; c && i < c->nsignals; i++) if (!strcmp(c->signals[i].id, key)) si = i;
            if (si >= 0) value_text(v, sizeof(v), si);
            else snprintf(v, sizeof(v), "{%s?}", key);
        }
        int w = snprintf(out + o, size - o, "%s", v);
        if (w > 0) o += (size_t)w;
        if (o >= size) o = size - 1;
    }
}

static void build(lcd_t *s)
{
    static char all[1536];
    const char *lines[64];
    int n = 0;
    char exp[MAXR][160];
    if (s->msg_ms > 0) {
        snprintf(all, sizeof(all), "%s", s->msg);
    } else if (s->screen) {
        display_text(all, sizeof(all));
    } else {
        size_t o = 0;
        all[0] = 0;
        for (int r = 0; r < s->rows; r++) {
            expand(exp[r], sizeof(exp[r]), s->tpl[r]);
            int w = snprintf(all + o, sizeof(all) - o, "%s%s", r ? "\n" : "", exp[r]);
            if (w > 0) o += (size_t)w;
            if (o >= sizeof(all)) break;
        }
    }
    for (char *p = all; p && n < 64;) {
        lines[n++] = p;
        p = strchr(p, '\n');
        if (p) *p++ = 0;
    }
    s->pages = s->msg_ms > 0 || !s->screen ? 1 : (n + s->rows - 1) / s->rows;
    if (s->pages < 1) s->pages = 1;
    if (s->page >= s->pages) s->page = 0;
    int first = s->msg_ms > 0 || !s->screen ? 0 : s->page * s->rows;
    for (int r = 0; r < s->rows; r++) {
        int k = first + r;
        to_row(s->want[r], s->cols, k < n ? lines[k] : "");
    }
}

/* ------------------------------------------------------------------ driver */

static const char *lcd_check(const cfg_t *c, const mod_cfg_t *m)
{
    static char e[80];
    for (int i = 0; i < 8; i++) {
        int g = pin_of(m, PIN_KEYS[i]);
        if (g < 0) {
            if (i < 6) { snprintf(e, sizeof(e), "LCD: choose the %s pin", PIN_KEYS[i]); return e; }
            continue;
        }
        if (!board_pin_exists(g)) { snprintf(e, sizeof(e), "LCD: GPIO%d is not on the board", g); return e; }
        if (board_reserved_reason(g)) { snprintf(e, sizeof(e), "LCD: GPIO%d is reserved (%s)", g, board_reserved_reason(g)); return e; }
        if (board_pin_input_only(g)) { snprintf(e, sizeof(e), "LCD: GPIO%d is input only", g); return e; }
        for (int j = 0; j < i; j++) {
            if (pin_of(m, PIN_KEYS[j]) == g) { snprintf(e, sizeof(e), "LCD: GPIO%d twice", g); return e; }
        }
    }
    int cols = (int)drv_num(m, "cols", 16), rows = (int)drv_num(m, "rows", 2);
    if (cols < 8 || cols > MAXC) return "LCD: 8 ... 40 columns";
    if (rows != 1 && rows != 2 && rows != 4) return "LCD: 1, 2 or 4 rows";
    if (rows == 4 && cols > 20) return "LCD: 4 rows up to 20 columns";
    return NULL;
}

static int lcd_gpios(const mod_cfg_t *m, int *out, int max)
{
    int n = 0;
    for (int i = 0; i < 8; i++) {
        int g = pin_of(m, PIN_KEYS[i]);
        if (g >= 0 && n < max) out[n++] = g;
    }
    return n;
}

static void *lcd_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    lcd_t *s = drv_alloc(sizeof(lcd_t));
    if (!s) DRV_ERR("no memory");
    s->rs = pin_of(m, "rs");
    s->en = pin_of(m, "en");
    for (int i = 0; i < 4; i++) s->d[i] = pin_of(m, PIN_KEYS[2 + i]);
    s->rw = pin_of(m, "rw");
    s->bl = pin_of(m, "bl");
    s->bl_ch = -1;
    s->bl_duty = -1;
    s->dim = drv_bool(m, "dim", true);
    s->cols = (int)drv_num(m, "cols", 16);
    s->rows = (int)drv_num(m, "rows", 2);
    s->screen = strcmp(drv_str(m, "content", "screen"), "lines") != 0;
    for (int r = 0; r < MAXR; r++) {
        char k[8];
        snprintf(k, sizeof(k), "line%d", r + 1);
        snprintf(s->tpl[r], sizeof(s->tpl[r]), "%s", drv_str(m, k, ""));
    }
    s->page_ms = (int)(drv_num(m, "page_s", 4) * 1000);
    if (s->page_ms < 1000) s->page_ms = 1000;
    uint64_t mask = 0;
    for (int i = 0; i < 8; i++) {
        int g = pin_of(m, PIN_KEYS[i]);
        if (g >= 0) mask |= 1ULL << g;
    }
    gpio_config_t io = {.pin_bit_mask = mask, .mode = GPIO_MODE_OUTPUT};
    if (gpio_config(&io) != ESP_OK) { free(s); DRV_ERR("LCD: GPIO setup failed"); }
    if (s->rw >= 0) gpio_set_level(s->rw, 0);   /* write only */
    if (s->bl >= 0) {
        s->bl_ch = io_ledc_alloc(s->bl, 1000, 10, false);
        if (s->bl_ch < 0) ESP_LOGW("lcd", "no free PWM channel: backlight on/off only");
    }
    set_backlight(s, drv_bool(m, "backlight", true));
    backlight_pwm(s);
    lcd_init(s);
    s->build_t = 1000;   /* build right away */
    return s;
}

static void lcd_stop(void *st)
{
    lcd_t *s = st;
    put(s, 0x01, false);   /* clear: no stale text from the old preset */
    esp_rom_delay_us(2000);
    set_backlight(s, false);
    io_ledc_free(s->bl_ch);
    for (int i = 0; i < 8; i++) {
        int g = i < 6 ? (i == 0 ? s->rs : i == 1 ? s->en : s->d[i - 2]) : i == 6 ? s->rw : s->bl;
        if (g >= 0) gpio_reset_pin(g);
    }
    free(s);
}

static void lcd_tick(void *st, uint32_t dt)
{
    lcd_t *s = st;
    backlight_pwm(s);
    if (s->msg_ms > 0) {
        s->msg_ms -= (int)dt;
        if (s->msg_ms <= 0) s->build_t = 1000;
    }
    s->page_t += (int)dt;
    if (s->page_t >= s->page_ms) {
        s->page_t = 0;
        if (s->pages > 1) { s->page = (s->page + 1) % s->pages; s->build_t = 1000; }
    }
    s->build_t += (int)dt;
    if (s->build_t >= 500) {
        s->build_t = 0;
        build(s);
    }
    /* write the changed part of one row */
    for (int k = 0; k < s->rows; k++) {
        int r = (s->row_next + k) % s->rows;
        int a = 0, b = s->cols - 1;
        while (a < s->cols && s->want[r][a] == s->shown[r][a]) a++;
        if (a == s->cols) continue;
        while (b > a && s->want[r][b] == s->shown[r][b]) b--;
        goto_rc(s, r, a);
        for (int c = a; c <= b; c++) put(s, (uint8_t)s->want[r][c], true);
        memcpy(&s->shown[r][a], &s->want[r][a], (size_t)(b - a + 1));
        s->row_next = (r + 1) % s->rows;
        break;
    }
}

static float lcd_out(void *st, int i)
{
    lcd_t *s = st;
    return i == 0 ? s->page + 1 : s->backlight;
}

static const char *lcd_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    lcd_t *s = st;
    if (!strcmp(action, "backlight")) {
        cJSON *on = cJSON_GetObjectItem(args, "on");
        set_backlight(s, cJSON_IsBool(on) ? cJSON_IsTrue(on) : !s->backlight);
        return NULL;
    }
    if (!strcmp(action, "message")) {
        cJSON *t = cJSON_GetObjectItem(args, "text"), *sec = cJSON_GetObjectItem(args, "seconds");
        if (!cJSON_IsString(t)) return "message: text";
        snprintf(s->msg, sizeof(s->msg), "%s", t->valuestring);
        for (char *p = s->msg; (p = strchr(p, '|')); ) *p = '\n';   /* "|" = next row */
        s->msg_ms = (int)((cJSON_IsNumber(sec) ? sec->valuedouble : 5) * 1000);
        if (s->msg_ms < 1000) s->msg_ms = 1000;
        s->build_t = 1000;
        return NULL;
    }
    if (!strcmp(action, "reinit")) {   /* garbage on the LCD (a glitch on E): start it over */
        lcd_init(s);
        s->build_t = 1000;
        return NULL;
    }
    return "lcd: backlight {on} / message {text, seconds} / reinit";
}

static void lcd_info(void *st, cJSON *o)
{
    lcd_t *s = st;
    cJSON *a = cJSON_AddArrayToObject(o, "text");
    for (int r = 0; r < s->rows; r++) {
        char row[MAXC + 1];
        memcpy(row, s->shown[r], (size_t)s->cols);
        row[s->cols] = 0;
        for (int i = 0; i < s->cols; i++) if ((unsigned char)row[i] >= 0x80) row[i] = '*';
        cJSON_AddItemToArray(a, cJSON_CreateString(row));
    }
    cJSON_AddNumberToObject(o, "pages", s->pages);
}

const mod_drv_t DRV_LCD = {
    .type = "lcd", .outs = LCD_OUTS, .check = lcd_check, .gpios = lcd_gpios, .start = lcd_start,
    .stop = lcd_stop, .tick = lcd_tick, .out = lcd_out, .cmd = lcd_cmd, .info = lcd_info,
};
