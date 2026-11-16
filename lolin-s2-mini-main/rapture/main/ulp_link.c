/*
 * Main CPU side of the ULP link: shared 32-bit variables in RTC slow memory.
 *
 * The ULP keeps running across a main-CPU reboot (software reset, panic,
 * watchdog). In that case we must NOT reload it, or the pump would glitch.
 * It is started at boot on every S2 / S3 (ulp_link_init): it watches the main
 * CPU and drives the square wave; the pump module only sets its pins.
 */
#include <string.h>
#include <inttypes.h>
#include "esp_log.h"
#include "esp_system.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "esp_rom_crc.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "ulp_riscv.h"
#include "ulp_main.h"
#include "ulp_link.h"

/* ulp_main.h declares plain uint32_t; the ULP changes them, so go through volatile */
#define U32(v) (*(volatile uint32_t *)&(v))

static const char *TAG = "ulp_link";
static SemaphoreHandle_t s_lock;
static bool s_attached;
static volatile bool s_running;   /* the pump module exists: keep the ULP alive */

/* CRC of the ULP image we loaded last time; survives main-CPU reboots (RTC memory).
 * If a new firmware carries a different ULP program, it no longer matches -> reload. */
static RTC_NOINIT_ATTR uint32_t s_loaded_ulp_crc;

extern const uint8_t ulp_main_bin_start[] asm("_binary_ulp_main_bin_start");
extern const uint8_t ulp_main_bin_end[]   asm("_binary_ulp_main_bin_end");

static pump_pins_t s_pins;   /* wiring from the pump_guard module */

static void write_pins(const pump_pins_t *p)
{
    s_pins = *p;
    U32(ulp_cfg_pin_pressure) = p->pressure;
    U32(ulp_cfg_pin_button)   = p->button;
    U32(ulp_cfg_pin_pump)     = p->pump;
    U32(ulp_cfg_pin_state)    = p->state;
    U32(ulp_cfg_pin_flags)    = p->flags;
}

static void write_config(const pump_config_t *c)
{
    write_pins(&s_pins);
    U32(ulp_cfg_mode)        = c->mode;
    U32(ulp_cfg_debounce_ms) = c->debounce_ms;
    U32(ulp_cfg_check_ms)    = c->check_ms;
    U32(ulp_cfg_max_run_ms)  = c->max_run_ms;
    U32(ulp_cfg_pause_ms)    = c->pause_ms;
    U32(ulp_cfg_adc_min_mv)  = c->adc_min_mv;
    U32(ulp_cfg_adc_delay_ms) = c->adc_delay_ms;
}

static bool ulp_is_alive(void)
{
    if (U32(ulp_magic) != ULP_MAGIC || U32(ulp_version) != ULP_VERSION) {
        return false;
    }
    uint32_t hb = U32(ulp_heartbeat);
    esp_rom_delay_us(30 * 1000);              /* ULP ticks every 10 ms */
    return U32(ulp_heartbeat) != hb;
}

static pump_config_t s_cfg_copy;

/* Loads and starts the ULP program from scratch (pump restarts from step 1). */
static void load_and_run(const pump_config_t *cfg, uint32_t crc, size_t bin_size)
{
    ulp_riscv_halt();                         /* in case an old ULP image is still running */
    ESP_ERROR_CHECK(ulp_riscv_load_binary(ulp_main_bin_start, bin_size));
    s_loaded_ulp_crc = crc;
    write_config(cfg);
    ESP_ERROR_CHECK(ulp_riscv_run());
    for (int i = 0; i < 50 && U32(ulp_magic) != ULP_MAGIC; i++) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (U32(ulp_magic) != ULP_MAGIC) {
        ESP_LOGE(TAG, "ULP did not start");
    }
}

/* First boot after an OTA update from ANOTHER program: its RTC memory use may have
 * damaged a still-running ULP, so never attach in that case. */
static bool previous_was_other_program(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (!running || esp_ota_get_state_partition(running, &st) != ESP_OK || st != ESP_OTA_IMG_PENDING_VERIFY) {
        return false;   /* not the first boot after an update */
    }
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    esp_app_desc_t prev;
    if (!other || esp_ota_get_partition_description(other, &prev) != ESP_OK) return false;
    bool differs = strncmp(prev.project_name, esp_app_get_description()->project_name, sizeof(prev.project_name)) != 0;
    if (differs) ESP_LOGW(TAG, "previous program was '%s': starting a fresh ULP", prev.project_name);
    return differs;
}

/* The ULP must always run: if its heartbeat stops (memory damaged, crashed),
 * reload it so the pump is never left without control. */
static void ulp_watchdog_task(void *arg)
{
    uint32_t last = U32(ulp_heartbeat), still_ms = 0;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(500));
        if (!s_running) { still_ms = 0; continue; }
        uint32_t hb = U32(ulp_heartbeat);
        still_ms = (hb == last) ? still_ms + 500 : 0;
        last = hb;
        if (still_ms >= 3000) {
            ESP_LOGE(TAG, "ULP stopped (heartbeat frozen at %" PRIu32 "): restarting it", hb);
            size_t bin_size = ulp_main_bin_end - ulp_main_bin_start;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            load_and_run(&s_cfg_copy, esp_rom_crc32_le(0, ulp_main_bin_start, bin_size), bin_size);
            s_attached = false;
            xSemaphoreGive(s_lock);
            ulp_link_apply_pending();   /* square wave, TRIAC */
            still_ms = 0;
            last = U32(ulp_heartbeat);
        }
    }
}

static const pump_pins_t s_no_pins = {.flags = PF_DEFAULT};
static const pump_config_t s_idle_cfg = {
    .mode = MODE_AUTO, .debounce_ms = 300, .check_ms = 60000, .pause_ms = 1800000, .adc_delay_ms = 5000,
};

/* At boot: attach to the ULP that survived a reboot, or load it (no pump pins). */
bool ulp_link_init(void)
{
    if (s_lock) return s_attached;
    s_lock = xSemaphoreCreateMutex();
    s_cfg_copy = s_idle_cfg;
    s_pins = s_no_pins;

    esp_reset_reason_t rr = esp_reset_reason();
    bool warm = rr != ESP_RST_POWERON && rr != ESP_RST_EXT && rr != ESP_RST_BROWNOUT &&
                rr != ESP_RST_UNKNOWN;

    size_t bin_size = ulp_main_bin_end - ulp_main_bin_start;
    uint32_t crc = esp_rom_crc32_le(0, ulp_main_bin_start, bin_size);

    bool attach = warm && s_loaded_ulp_crc == crc && !previous_was_other_program() && ulp_is_alive();
    if (attach) {
        s_attached = true;
        ESP_LOGW(TAG, "ULP survived reboot (reason %d): attached, pump control was not interrupted", rr);
    } else {
        ESP_LOGI(TAG, "starting ULP (reset reason %d, image crc %08" PRIx32 ")", rr, crc);
        U32(ulp_wdt_fired) = 0;
        load_and_run(&s_idle_cfg, crc, bin_size);
    }
    xTaskCreate(ulp_watchdog_task, "ulp_wdt", 3072, NULL, 7, NULL);
    s_running = true;
    return attach;
}

/* The pump module: its settings and pins (the ULP is already running). */
bool ulp_link_start(const pump_config_t *cfg, const pump_pins_t *pins)
{
    ulp_link_init();
    ulp_link_set_pins(pins);
    ulp_link_set_config(cfg);
    return s_attached;
}

bool ulp_link_attached(void)
{
    return s_attached;
}

static esp_err_t wait_ack(volatile uint32_t *ack, uint32_t seq)
{
    for (int i = 0; i < 20; i++) {             /* up to ~200 ms */
        if (*ack == seq) return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return ESP_ERR_TIMEOUT;
}

esp_err_t ulp_link_set_config(const pump_config_t *cfg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg_copy = *cfg;
    write_config(cfg);
    uint32_t seq = U32(ulp_cfg_seq) + 1;
    U32(ulp_cfg_seq) = seq;                   /* data first, then sequence */
    esp_err_t err = wait_ack(&U32(ulp_cfg_ack), seq);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t ulp_link_command(uint32_t code, uint32_t arg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    U32(ulp_cmd_code) = code;
    U32(ulp_cmd_arg) = arg;
    uint32_t seq = U32(ulp_cmd_seq) + 1;
    U32(ulp_cmd_seq) = seq;
    esp_err_t err = wait_ack(&U32(ulp_cmd_ack), seq);
    if (err == ESP_OK && U32(ulp_cmd_result) != 0) {
        err = ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(s_lock);
    return err;
}

void ulp_link_status(pump_status_t *st)
{
    static uint32_t last_hb;
    static int64_t last_change_us;

    memset(st, 0, sizeof(*st));
    st->heartbeat     = U32(ulp_heartbeat);
    st->uptime_ms     = U32(ulp_uptime_ms);
    st->inputs        = U32(ulp_inputs);
    st->pump_on       = U32(ulp_pump_on);
    st->phase          = U32(ulp_phase);
    st->phase_ms       = U32(ulp_phase_ms);
    st->no_pressure_ms = U32(ulp_no_pressure_ms);
    st->pause_left_ms  = U32(ulp_pause_left_ms);
    st->start_reason   = U32(ulp_start_reason);
    st->stop_reason    = U32(ulp_stop_reason);
    st->starts         = U32(ulp_starts);
    st->dry_count      = U32(ulp_dry_count);
    st->low_level_ms   = U32(ulp_low_level_ms);
    st->low_count      = U32(ulp_low_count);
    st->adc_fresh      = U32(ulp_adc_fresh) != 0;
    st->total_on_s     = U32(ulp_total_on_s);
    st->active.mode        = U32(ulp_act_mode);
    st->active.debounce_ms = U32(ulp_act_debounce_ms);
    st->active.check_ms    = U32(ulp_act_check_ms);
    st->active.max_run_ms  = U32(ulp_act_max_run_ms);
    st->active.pause_ms    = U32(ulp_act_pause_ms);
    st->active.adc_min_mv  = U32(ulp_act_adc_min_mv);
    st->active.adc_delay_ms = U32(ulp_act_adc_delay_ms);

    /* alive = heartbeat changed within the last 100 ms */
    int64_t now = esp_timer_get_time();
    if (st->heartbeat != last_hb) {
        last_hb = st->heartbeat;
        last_change_us = now;
    }
    st->alive = U32(ulp_magic) == ULP_MAGIC && (now - last_change_us) < 100000;
}

void ulp_link_feed_adc(uint32_t mv)
{
    U32(ulp_adc_mv) = mv;
    U32(ulp_adc_seq) = U32(ulp_adc_seq) + 1;
}

const char *ulp_phase_str(uint32_t p)
{
    switch (p) {
    case PHASE_RUN:      return "run";
    case PHASE_STOPPED:  return "stopped";
    case PHASE_MODE_OFF: return "mode_off";
    default:             return "unknown";
    }
}

const char *ulp_start_str(uint32_t why)
{
    switch (why) {
    case START_POWER:  return "power";
    case START_AUTO:   return "auto";
    case START_BUTTON: return "button";
    case START_APP:    return "app";
    case START_MODE:   return "mode";
    default:           return "unknown";
    }
}

const char *ulp_stop_str(uint32_t why)
{
    switch (why) {
    case STOP_NONE:        return "none";
    case STOP_NO_PRESSURE: return "no_pressure";
    case STOP_MAX_RUN:     return "max_run";
    case STOP_APP:         return "app";
    case STOP_LOW_LEVEL:   return "low_level";
    default:               return "unknown";
    }
}

const char *ulp_mode_str(uint32_t m)
{
    return m == MODE_AUTO ? "auto" : "off";
}

esp_err_t ulp_link_set_pins(const pump_pins_t *p)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    write_pins(p);
    uint32_t seq = U32(ulp_cfg_seq) + 1;
    U32(ulp_cfg_seq) = seq;
    esp_err_t err = wait_ack(&U32(ulp_cfg_ack), seq);
    xSemaphoreGive(s_lock);
    return err;
}

void ulp_link_active_pins(pump_pins_t *p)
{
    p->pressure = U32(ulp_act_pin_pressure);
    p->button   = U32(ulp_act_pin_button);
    p->pump     = U32(ulp_act_pin_pump);
    p->state    = U32(ulp_act_pin_state);
    p->flags    = U32(ulp_act_pin_flags);
    p->adc      = s_pins.adc;
}

/* the pump module was removed: the ULP gives its pins back and keeps running */
void ulp_link_stop(void)
{
    if (!s_lock) return;
    ulp_link_set_pins(&s_no_pins);
    ulp_link_set_config(&s_idle_cfg);
}

/* ------------------------------------------------------------------ watchdog, square wave */

void ulp_link_feed_main(void)
{
    if (s_running) U32(ulp_main_beat) = U32(ulp_main_beat) + 1;
}

void ulp_link_set_wdt(uint32_t ms)
{
    if (!s_running) return;
    U32(ulp_main_beat) = U32(ulp_main_beat) + 1;   /* the time starts now */
    U32(ulp_cfg_wdt_ms) = ms;
}

uint32_t ulp_link_wdt_fired(void)
{
    if (!s_running || !U32(ulp_wdt_fired)) return 0;
    U32(ulp_wdt_fired) = 0;
    return U32(ulp_wdt_resets);
}

uint32_t ulp_link_wdt_resets(void) { return s_running ? U32(ulp_wdt_resets) : 0; }

/* asked for before the ULP was up (the preset starts before health_start) */
static bool s_sq_req;
static uint32_t s_sq_req_pin, s_sq_req_half;

void ulp_link_set_square(uint32_t pin, uint32_t half_ms)
{
    s_sq_req = true;
    s_sq_req_pin = pin;
    s_sq_req_half = half_ms;
    if (!s_running) return;
    U32(ulp_cfg_sq_half_ms) = half_ms;
    U32(ulp_cfg_sq_pin) = pin;
}

uint32_t ulp_link_square_pin(void) { return s_running ? U32(ulp_act_sq_pin) : 0; }

bool ulp_link_running(void) { return s_running; }

/* ------------------------------------------------------------------ TRIAC phase control */

static bool s_tr_req;
static triac_cfg_t s_tr;
static float s_tr_cyc_ms;            /* ULP cycles in a real millisecond (0 = not measured yet) */
static uint32_t s_tr_hb0;
static int64_t s_tr_t0, s_tr_last_us;

/* accepted half period in ULP cycles, from the clock measured so far */
static void tr_write_bounds(void)
{
    float cyc = s_tr_cyc_ms > 0 ? s_tr_cyc_ms : (float)U32(ulp_tr_cyc_ms);
    float half = cyc * 500.0f / s_tr.hz;
    U32(ulp_cfg_tr_half_min) = (uint32_t)(half / (1 + s_tr.tol));   /* hz * (1 + tol) */
    U32(ulp_cfg_tr_half_max) = (uint32_t)(half / (1 - s_tr.tol));   /* hz * (1 - tol) */
}

void ulp_link_set_triac(const triac_cfg_t *t)
{
    s_tr_req = true;
    if (t) s_tr = *t;
    else memset(&s_tr, 0, sizeof(s_tr));
    if (!s_running) return;
    if (!t) {   /* (the level stays as it is while the module restarts: no flicker) */
        U32(ulp_tr_level) = 0;
        U32(ulp_cfg_tr_zc_pin) = 0;
        U32(ulp_cfg_tr_gate_pin) = 0;
        return;
    }
    U32(ulp_cfg_tr_steps) = t->steps;
    U32(ulp_cfg_tr_sync) = (uint32_t)(t->sync_s * 2 * t->hz + 0.5f);
    tr_write_bounds();
    U32(ulp_cfg_tr_flags) = t->flags;
    U32(ulp_cfg_tr_gate_pin) = t->gate;
    U32(ulp_cfg_tr_zc_pin) = t->zc;
    s_tr_t0 = 0;
}

void ulp_link_triac_level(uint32_t n)
{
    if (s_running) U32(ulp_tr_level) = n;
}

void ulp_link_triac_tick(void)
{
    if (!s_running || !s_tr.zc) return;
    int64_t now = esp_timer_get_time();
    if (now - s_tr_last_us < 1000000) return;   /* once a second */
    s_tr_last_us = now;
    uint32_t hb = U32(ulp_heartbeat);   /* one per 10 ms of the ULP's own clock */
    if (!s_tr_t0 || hb < s_tr_hb0) {
        s_tr_t0 = now;
        s_tr_hb0 = hb;
        return;
    }
    int64_t us = now - s_tr_t0;
    if (us < 2000000) return;
    s_tr_cyc_ms = (float)((double)(hb - s_tr_hb0) * 10.0 * U32(ulp_tr_cyc_ms) * 1000.0 / (double)us);
    tr_write_bounds();
    if (us > 60000000) {   /* a new window each minute: the RC clock drifts with temperature */
        s_tr_t0 = now;
        s_tr_hb0 = hb;
    }
}

void ulp_link_triac_status(triac_status_t *st)
{
    memset(st, 0, sizeof(*st));
    if (!s_running) return;
    st->state  = U32(ulp_tr_state);
    st->edges  = U32(ulp_tr_edges);
    st->fires  = U32(ulp_tr_fires);
    st->losses = U32(ulp_tr_losses);
    st->noise  = U32(ulp_tr_noise);
    uint32_t half = U32(ulp_tr_half);
    float cyc = s_tr_cyc_ms > 0 ? s_tr_cyc_ms : (float)U32(ulp_tr_cyc_ms);
    if (half && (st->state == TR_SYNC || st->state == TR_LOCKED)) st->freq = cyc * 500.0f / half;
}

void ulp_link_apply_pending(void)
{
    if (s_running && s_sq_req) ulp_link_set_square(s_sq_req_pin, s_sq_req_half);
    if (s_running && s_tr_req) ulp_link_set_triac(s_tr.zc ? &s_tr : NULL);
}
