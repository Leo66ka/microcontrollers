/*
 * Bluetooth LE link to the app: a GATT server with one service, the same
 * JSON API as HTTP and USB (api_handle).
 *
 *   service 3f6a0001-5d2b-4c7e-9a41-8e2f1b7c0d55
 *   RX      3f6a0002-...  write / write without response: request bytes,
 *                         a line ends with '\n' ({"id":1,"cmd":"status"}\n)
 *   TX      3f6a0003-...  notify: the reply line ("{...}\n"), split into
 *                         pieces of (MTU - 3) bytes
 *
 * Advertises the service and the board's id ("tor-a1b2c3") as its name.
 * One connection at a time; advertising resumes when it ends.
 * No pairing: like the HTTP API, anyone in range may talk to the board.
 *
 * Built only where the chip has Bluetooth (S3, C3, C6) and the sdkconfig
 * enables NimBLE; the S2 has no radio for it.
 */
#include "ble.h"
#include "sdkconfig.h"

#if CONFIG_BT_NIMBLE_ENABLED

#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "api.h"
#include "settings.h"

static const char *TAG = "ble";

#define LINE_MAX_LEN (64 * 1024)   /* a whole preset fits, as over USB */

/* 3f6a000x-5d2b-4c7e-9a41-8e2f1b7c0d55, bytes in little-endian order */
#define TOR_UUID(x) BLE_UUID128_INIT(0x55, 0x0d, 0x7c, 0x1b, 0x2f, 0x8e, 0x41, 0x9a, \
                                     0x7e, 0x4c, 0x2b, 0x5d, (x), 0x00, 0x6a, 0x3f)
static const ble_uuid128_t SVC_UUID = TOR_UUID(0x01);
static const ble_uuid128_t RX_UUID = TOR_UUID(0x02);
static const ble_uuid128_t TX_UUID = TOR_UUID(0x03);

static uint8_t s_own_addr_type;
static uint16_t s_tx_handle;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static QueueHandle_t s_lines;
/* restarts advertising a little later: in the disconnect event the old
 * connection still counts, and with one connection allowed it would fail */
static TimerHandle_t s_adv_timer;

/* request bytes -> lines (NimBLE host task only) */
static char *s_rx_line;
static size_t s_rx_len, s_rx_cap;
static bool s_rx_overflow;

static void advertise(void);
static void advertise_later(int ms);

static void *big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

static void rx_reset(void)
{
    free(s_rx_line);
    s_rx_line = NULL;
    s_rx_len = s_rx_cap = 0;
    s_rx_overflow = false;
}

static void rx_feed(const uint8_t *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = (char)buf[i];
        if (c == '\r' || c == '\n') {
            if (s_rx_len > 0 && !s_rx_overflow && s_rx_line) {
                s_rx_line[s_rx_len] = 0;
                char *line = strdup(s_rx_line);
                if (line && xQueueSend(s_lines, &line, 0) != pdTRUE) free(line);
            }
            /* keep a small buffer, drop a big one (a preset was sent) */
            if (s_rx_cap > 4096) rx_reset();
            s_rx_len = 0;
            s_rx_overflow = false;
        } else if (s_rx_len < LINE_MAX_LEN - 1) {
            if (s_rx_len + 1 >= s_rx_cap) {
                size_t cap = s_rx_cap ? s_rx_cap * 2 : 1024;
                if (cap > LINE_MAX_LEN) cap = LINE_MAX_LEN;
                char *nb = big_alloc(cap);
                if (!nb) { s_rx_overflow = true; continue; }
                if (s_rx_line) memcpy(nb, s_rx_line, s_rx_len);
                free(s_rx_line);
                s_rx_line = nb;
                s_rx_cap = cap;
            }
            s_rx_line[s_rx_len++] = c;
        } else {
            s_rx_overflow = true;
        }
    }
}

/* ------------------------------------------------------------------ GATT */

static int rx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint8_t buf[256];
    for (struct os_mbuf *om = ctxt->om; om; om = SLIST_NEXT(om, om_next)) {
        /* chained mbufs: feed each piece as it is */
        size_t n = om->om_len;
        const uint8_t *p = om->om_data;
        while (n) {
            size_t k = n < sizeof(buf) ? n : sizeof(buf);
            memcpy(buf, p, k);
            rx_feed(buf, k);
            p += k;
            n -= k;
        }
    }
    return 0;
}

static int tx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    return 0;   /* notify only: a read returns nothing */
}

static const struct ble_gatt_svc_def SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = &RX_UUID.u, .access_cb = rx_access,
             .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
            {.uuid = &TX_UUID.u, .access_cb = tx_access, .val_handle = &s_tx_handle,
             .flags = BLE_GATT_CHR_F_NOTIFY},
            {0},
        },
    },
    {0},
};

/* ------------------------------------------------------------------ replies */

/* one reply line as notifications; waits while the host's buffers are full */
static void send_line(const char *s, size_t len)
{
    uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE) return;
    uint16_t mtu = ble_att_mtu(conn);
    size_t piece = mtu > 23 ? mtu - 3 : 20;
    size_t off = 0;
    int waited = 0;
    while (off < len) {
        if (s_conn != conn) return;   /* the app went away */
        size_t n = len - off < piece ? len - off : piece;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(s + off, n);
        int rc = om ? ble_gatts_notify_custom(conn, s_tx_handle, om) : BLE_HS_ENOMEM;
        if (rc == 0) {
            off += n;
            waited = 0;
        } else if ((rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY) && waited < 3000) {
            vTaskDelay(pdMS_TO_TICKS(10));   /* notify consumed om: a new one next time */
            waited += 10;
        } else {
            ESP_LOGW(TAG, "notify failed (%d), reply dropped", rc);
            return;
        }
    }
}

static void ble_task(void *arg)
{
    while (1) {
        char *line;
        if (xQueueReceive(s_lines, &line, portMAX_DELAY) != pdTRUE) continue;
        if (!line) {   /* from adv_timer_cb */
            advertise();
            continue;
        }
        if (line[0] == '{') {
            char *out = api_handle(line, "ble");
            if (out) {
                size_t len = strlen(out);
                out = realloc(out, len + 2);
                if (out) {
                    out[len] = '\n';
                    out[len + 1] = 0;
                    send_line(out, len + 1);
                }
                free(out);
            }
        }
        free(line);
    }
}

/* ------------------------------------------------------------------ GAP */

static int gap_event(struct ble_gap_event *e, void *arg)
{
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT: {
        /* A peripheral's CONNECT comes after the host reads the peer's version
         * and features; if that read fails the status is not 0 although the
         * link is up. Trust the link, not the status.
         * 0x1A (unsupported remote feature) is normal: many PC adapters do not
         * answer a feature request started by the peripheral. */
        struct ble_gap_conn_desc d;
        int st = e->connect.status;
        if (st == 0 || st == BLE_ERR_UNSUPP_REM_FEATURE) {
            s_conn = e->connect.conn_handle;
            ESP_LOGI(TAG, "app connected");
        } else if (ble_gap_conn_find(e->connect.conn_handle, &d) == 0) {
            s_conn = e->connect.conn_handle;
            ESP_LOGW(TAG, "app connected, peer info read failed (%d)", st);
        } else {
            ESP_LOGW(TAG, "connect failed (%d)", e->connect.status);
            advertise_later(100);
        }
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        /* the app turned on replies: it is surely connected */
        if (e->subscribe.attr_handle == s_tx_handle && e->subscribe.cur_notify &&
            s_conn != e->subscribe.conn_handle) {
            s_conn = e->subscribe.conn_handle;
            ESP_LOGI(TAG, "app subscribed");
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "app disconnected (%d)", e->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        rx_reset();
        advertise_later(100);
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise_later(100);
        break;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %d", e->mtu.value);
        break;
    default:
        break;
    }
    return 0;
}

static void advertise(void)
{
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) return;
    /* advertising packet: flags + the service (18 bytes); the name goes in the scan response */
    struct ble_hs_adv_fields f = {0};
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.uuids128 = &SVC_UUID;
    f.num_uuids128 = 1;
    f.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&f);
    if (rc) { ESP_LOGE(TAG, "adv fields: %d", rc); return; }

    struct ble_hs_adv_fields r = {0};
    const char *name = ble_svc_gap_device_name();
    r.name = (uint8_t *)name;
    r.name_len = strlen(name);
    r.name_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&r);

    struct ble_gap_adv_params p = {0};
    p.conn_mode = BLE_GAP_CONN_MODE_UND;
    p.disc_mode = BLE_GAP_DISC_MODE_GEN;
    p.itvl_min = BLE_GAP_ADV_ITVL_MS(200);   /* slow: Wi-Fi shares the radio */
    p.itvl_max = BLE_GAP_ADV_ITVL_MS(300);
    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "adv start: %d, again in 1 s", rc);
        advertise_later(1000);   /* never stay invisible */
    }
}

/* the timer task's stack is small: ble_task (NULL in the queue) advertises */
static void adv_timer_cb(TimerHandle_t t)
{
    char *none = NULL;
    if (xQueueSend(s_lines, &none, 0) != pdTRUE) advertise_later(200);
}

static void advertise_later(int ms)
{
    if (!s_adv_timer) return;
    xTimerChangePeriod(s_adv_timer, pdMS_TO_TICKS(ms), 0);   /* also starts it */
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    ESP_LOGI(TAG, "advertising as %s", ble_svc_gap_device_name());
    advertise();
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "host reset (%d)", reason);
}

static void host_task(void *arg)
{
    nimble_port_run();   /* returns only after nimble_port_stop() */
    nimble_port_freertos_deinit();
}

void ble_start(void)
{
    esp_err_t e = nimble_port_init();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE init failed: %s", esp_err_to_name(e));
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_gatts_count_cfg(SVCS) || ble_gatts_add_svcs(SVCS)) {
        ESP_LOGE(TAG, "GATT service not added");
        return;
    }
    ble_svc_gap_device_name_set(device_id());
    s_lines = xQueueCreate(4, sizeof(char *));
    s_adv_timer = xTimerCreate("ble_adv", pdMS_TO_TICKS(100), pdFALSE, NULL, adv_timer_cb);
    /* api_handle may build a big reply (get_preset): same stack as the USB task */
    xTaskCreate(ble_task, "ble_api", 6144, NULL, 5, NULL);
    nimble_port_freertos_init(host_task);
}

bool ble_available(void) { return true; }
bool ble_connected(void) { return s_conn != BLE_HS_CONN_HANDLE_NONE; }

#else   /* no Bluetooth on this chip or in this build */

void ble_start(void) {}
bool ble_available(void) { return false; }
bool ble_connected(void) { return false; }

#endif
