#include <stdlib.h>
#include <string.h>
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "store.h"

static const char *TAG = "store";

#define STORE_BASE  0x320000u
#define SLOT_SIZE   0x70000u
#define MAGIC       0x52505431u   /* "RPT1" */
#define SECTOR      4096u

typedef struct {
    uint32_t magic;
    uint32_t seq;
    uint32_t len;
    uint32_t crc;
    uint32_t reserved[4];
} hdr_t;

static uint32_t slot_addr(int i) { return STORE_BASE + (uint32_t)i * SLOT_SIZE; }

/* sequence of a valid slot, 0 if empty or broken */
static uint32_t slot_seq(int i, hdr_t *out)
{
    hdr_t h;
    if (esp_flash_read(NULL, &h, slot_addr(i), sizeof(h)) != ESP_OK) return 0;
    if (h.magic != MAGIC || h.len == 0 || h.len > STORE_MAX_LEN) return 0;
    if (out) *out = h;
    return h.seq;
}

static char *read_slot(int i, const hdr_t *h)
{
    char *buf = malloc(h->len + 1);
    if (!buf) return NULL;
    if (esp_flash_read(NULL, buf, slot_addr(i) + sizeof(hdr_t), h->len) != ESP_OK ||
        esp_rom_crc32_le(0, (const uint8_t *)buf, h->len) != h->crc) {
        free(buf);
        return NULL;
    }
    buf[h->len] = 0;
    return buf;
}

char *store_load(size_t *len)
{
    hdr_t h[2] = {0};
    uint32_t s0 = slot_seq(0, &h[0]), s1 = slot_seq(1, &h[1]);
    int order[2] = {s1 > s0 ? 1 : 0, s1 > s0 ? 0 : 1};
    for (int k = 0; k < 2; k++) {
        int i = order[k];
        if (!(i ? s1 : s0)) continue;
        char *buf = read_slot(i, &h[i]);
        if (buf) {
            if (len) *len = h[i].len;
            ESP_LOGI(TAG, "config: slot %d, seq %u, %u bytes", i, (unsigned)h[i].seq, (unsigned)h[i].len);
            return buf;
        }
        ESP_LOGW(TAG, "slot %d is damaged, trying the other one", i);
    }
    return NULL;
}

esp_err_t store_save(const char *json, size_t len)
{
    if (len == 0 || len > STORE_MAX_LEN) return ESP_ERR_INVALID_SIZE;
    uint32_t s0 = slot_seq(0, NULL), s1 = slot_seq(1, NULL);
    int target = s0 <= s1 ? 0 : 1;   /* overwrite the older one */
    uint32_t seq = (s0 > s1 ? s0 : s1) + 1;
    uint32_t addr = slot_addr(target);
    uint32_t span = (sizeof(hdr_t) + len + SECTOR - 1) / SECTOR * SECTOR;
    esp_err_t e = esp_flash_erase_region(NULL, addr, span);
    if (e != ESP_OK) return e;
    /* data first, header last: a half-written slot has no valid header */
    e = esp_flash_write(NULL, json, addr + sizeof(hdr_t), len);
    if (e != ESP_OK) return e;
    hdr_t h = {.magic = MAGIC, .seq = seq, .len = len, .crc = esp_rom_crc32_le(0, (const uint8_t *)json, len)};
    e = esp_flash_write(NULL, &h, addr, sizeof(h));
    if (e != ESP_OK) return e;
    hdr_t chk;
    char *back = slot_seq(target, &chk) == seq ? read_slot(target, &chk) : NULL;
    if (!back) return ESP_ERR_INVALID_CRC;
    free(back);
    ESP_LOGI(TAG, "config saved: slot %d, seq %u, %u bytes", target, (unsigned)seq, (unsigned)len);
    return ESP_OK;
}

void store_erase(void)
{
    esp_flash_erase_region(NULL, slot_addr(0), SECTOR);
    esp_flash_erase_region(NULL, slot_addr(1), SECTOR);
}
