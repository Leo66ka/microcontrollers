#include <string.h>
#include "driver/i2c_master.h"
#include "hw.h"
#include "ssd1306.h"

#define W 128
#define H 64

static i2c_master_dev_handle_t s_dev;
static uint8_t s_buf[1 + W * H / 8];   /* 0x40 control byte + framebuffer */
#define FB (s_buf + 1)

/* Classic 5x7 font, ASCII 0x20..0x7E, column-major, LSB = top */
#include "font.h"


static esp_err_t cmd(const uint8_t *c, size_t n)
{
    uint8_t b[8] = {0x00};
    memcpy(b + 1, c, n);
    hw_i2c_lock();
    esp_err_t e = s_dev ? i2c_master_transmit(s_dev, b, n + 1, 100) : ESP_ERR_INVALID_STATE;
    hw_i2c_unlock();
    return e;
}

/* on the shared bus of the preset's i2c pin entry (hw.c) */
esp_err_t ssd1306_init(uint8_t addr)
{
    ssd1306_deinit();
    i2c_master_dev_handle_t dev = hw_i2c_add(addr, 400000);
    if (!dev) return ESP_ERR_NOT_FOUND;
    hw_i2c_lock();
    s_dev = dev;
    hw_i2c_unlock();
    esp_err_t err;

    static const uint8_t init[][3] = {
        {1, 0xAE},        /* display off           */
        {2, 0xD5, 0x80},  /* clock divide          */
        {2, 0xA8, 0x3F},  /* multiplex 64          */
        {2, 0xD3, 0x00},  /* offset 0              */
        {1, 0x40},        /* start line 0          */
        {2, 0x8D, 0x14},  /* charge pump on        */
        {2, 0x20, 0x00},  /* horizontal addressing */
        {1, 0xA1},        /* segment remap         */
        {1, 0xC8},        /* COM scan descending   */
        {2, 0xDA, 0x12},  /* COM pins              */
        {2, 0x81, 0xCF},  /* contrast              */
        {2, 0xD9, 0xF1},  /* precharge             */
        {2, 0xDB, 0x40},  /* VCOM detect           */
        {1, 0xA4},        /* resume from RAM       */
        {1, 0xA6},        /* normal (not inverted) */
        {1, 0xAF},        /* display on            */
    };
    for (size_t i = 0; i < sizeof(init) / sizeof(init[0]); i++) {
        err = cmd(&init[i][1], init[i][0]);
        if (err != ESP_OK) return err;
    }
    ssd1306_clear();
    return ssd1306_flush();
}

void ssd1306_clear(void)
{
    memset(FB, 0, W * H / 8);
}

/* Cyrillic -> Latin (lowercase table, index = code point - 0x430) */
static const char *const s_translit[32] = {
    "a", "b", "v", "g", "d", "e", "zh", "z", "i", "j", "k", "l", "m", "n", "o", "p",
    "r", "s", "t", "u", "f", "h", "c", "ch", "sh", "sch", "", "y", "", "e", "yu", "ya",
};

static int put_char(int x, int line, char c)
{
    if (x + 5 > W) return x;
    if (c < 0x20 || c > 0x7E) c = '?';
    memcpy(FB + line * W + x, font5x7[c - 0x20], 5);
    FB[line * W + x + 5] = 0;
    return x + 6;
}

void ssd1306_text(int col, int line, const char *s)
{
    if (line < 0 || line >= H / 8) return;
    const uint8_t *p = (const uint8_t *)s;
    int x = col * 6;
    while (*p && x + 5 <= W) {
        uint32_t cp = *p;
        if (cp >= 0xC0 && p[1]) {                     /* 2-byte UTF-8 */
            cp = ((cp & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else {
            p++;
        }
        if (cp < 0x80) { x = put_char(x, line, (char)cp); continue; }
        bool upper = cp >= 0x410 && cp < 0x430;
        uint32_t lower = upper ? cp + 0x20 : cp;
        const char *t = "?";
        if (lower >= 0x430 && lower < 0x450) t = s_translit[lower - 0x430];
        else if (cp == 0x401 || cp == 0x451) t = "e";   /* Ё ё */
        for (int i = 0; t[i]; i++) {
            char c = t[i];
            if (upper && i == 0 && c >= 'a' && c <= 'z') c -= 32;
            x = put_char(x, line, c);
        }
    }
}

void ssd1306_bar(int col, int line, int width, int fill)
{
    if (line < 0 || line >= H / 8) return;
    int x0 = col * 6;
    if (x0 + width > W) width = W - x0;
    if (width < 3) return;
    if (fill < 0) fill = 0;
    if (fill > 1000) fill = 1000;
    int filled = 1 + (width - 2) * fill / 1000;
    for (int i = 0; i < width; i++) {
        uint8_t col_bits;
        if (i == 0 || i == width - 1) col_bits = 0x7E;          /* frame sides */
        else if (i < filled) col_bits = 0x7E;                   /* filled */
        else col_bits = 0x42;                                   /* frame top/bottom */
        FB[line * W + x0 + i] = col_bits;
    }
}

void ssd1306_power(bool on)
{
    if (!s_dev) return;
    uint8_t c = on ? 0xAF : 0xAE;
    cmd(&c, 1);
}

/* Brightness 0..255. Contrast alone barely changes what the eye sees: the
 * pre-charge period and the VCOMH level matter more, so all three follow it. */
void ssd1306_contrast(uint8_t value)
{
    if (!s_dev) return;
    uint8_t pre = value < 32 ? 0x11 : value < 96 ? 0x22 : value < 176 ? 0x82 : 0xF1;
    uint8_t vcom = value < 64 ? 0x00 : value < 160 ? 0x20 : 0x40;
    uint8_t c1[2] = {0x81, value}, c2[2] = {0xD9, pre}, c3[2] = {0xDB, vcom};
    cmd(c1, 2);
    cmd(c2, 2);
    cmd(c3, 2);
}

const uint8_t *ssd1306_framebuffer(void)
{
    return FB;
}

esp_err_t ssd1306_flush(void)
{
    if (!s_dev) return ESP_ERR_INVALID_STATE;
    static const uint8_t win[] = {0x21, 0, W - 1, 0x22, 0, H / 8 - 1};
    esp_err_t err = cmd(win, sizeof(win));
    if (err != ESP_OK) return err;
    s_buf[0] = 0x40;
    hw_i2c_lock();
    err = s_dev ? i2c_master_transmit(s_dev, s_buf, sizeof(s_buf), 200) : ESP_ERR_INVALID_STATE;
    hw_i2c_unlock();
    return err;
}

void ssd1306_deinit(void)
{
    hw_i2c_lock();
    if (s_dev) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    hw_i2c_unlock();
}

bool ssd1306_ready(void)
{
    return s_dev != NULL;
}
