/*
 * pump_guard module: dry-run protection in the ULP coprocessor (keeps working
 * while the main CPU reboots or updates). Same logic as pump_controller:
 *   power on -> pump on; no pressure for check_s -> off; restart after pause_s
 *   (0 = wait for a start); optional max_run_s; button / app start runs until the
 *   shutdown condition; optional low level (any number signal) stops it like no
 *   pressure, ignored for forced starts.
 *
 * {"id":"pump","type":"pump_guard","name":"Насос",
 *  "pressure":14, "button":10, "pump":15, "state":8,            RTC GPIOs, 0 = not wired
 *  "pressure_active_high":false, "button_active_high":false, "state_active_high":false,
 *  "pump_active_low":false, "pull":{"pressure":"up","button":"up","state":"up"},
 *  "mode":"auto", "check_s":60, "max_run_s":0, "pause_s":1800, "debounce_ms":300,
 *  "level":{"signal":"water","min":1.2,"delay_s":5}}
 */
#include <math.h>
#include <string.h>
#include "esp_log.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "soc/rtc_cntl_reg.h"
#include "board.h"
#include "mod_impl.h"
#include "shared.h"
#include "sig.h"
#include "ulp_link.h"

static const char *TAG = "pump";

static const struct { const char *name; bool value; } OUTS[] = {
    {"on", 0}, {"pressure", 0}, {"button", 0}, {"state", 0}, {"running", 0}, {"stopped", 0},
    {"mode_auto", 0}, {"alive", 0}, {"low_level", 0},
    {"shutdown_in_s", 1}, {"pause_left_s", 1}, {"phase_s", 1}, {"starts", 1}, {"dry_count", 1},
    {"low_count", 1}, {"total_on_h", 1},
};
#define NOUTS (int)(sizeof(OUTS) / sizeof(OUTS[0]))

static const mod_cfg_t *s_m;
static int s_level_sig = -1;
static pump_status_t s_st;
static uint32_t s_poll_ms, s_feed_ms;
static bool s_started;
static pump_pins_t s_last_pins;   /* to give the pins back when the module goes away */

int pump_mod_out_index(const char *name)
{
    for (int i = 0; i < NOUTS; i++) if (!strcmp(OUTS[i].name, name)) return i;
    return -1;
}
const char *pump_mod_out_name(int i) { return i >= 0 && i < NOUTS ? OUTS[i].name : NULL; }
bool pump_mod_out_is_value(int i) { return i >= 0 && i < NOUTS && OUTS[i].value; }

static double num(const mod_cfg_t *m, const char *k, double def)
{
    cJSON *v = cJSON_GetObjectItem(m->p, k);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

static bool flag(const mod_cfg_t *m, const char *k, bool def)
{
    cJSON *v = cJSON_GetObjectItem(m->p, k);
    return cJSON_IsBool(v) ? cJSON_IsTrue(v) : def;
}

static const char *const ROLES[4] = {"pressure", "button", "pump", "state"};

int pump_mod_gpios(const mod_cfg_t *m, int *out, int max)
{
    int n = 0;
    for (int k = 0; k < 4 && n < max; k++) {
        int g = (int)num(m, ROLES[k], 0);
        if (g > 0) out[n++] = g;
    }
    return n;
}

static char s_err[128];

const char *pump_mod_check(const cfg_t *c, const mod_cfg_t *m)
{
    int pumps = 0;
    for (int i = 0; i < c->nmods; i++) pumps += c->mods[i].type == MOD_PUMP;
    if (pumps > 1) return "only one pump_guard module (one ULP)";
    if (num(m, "pump", 0) <= 0) return "pump_guard: the pump output pin is required";
    for (int k = 0; k < 4; k++) {
        int g = (int)num(m, ROLES[k], 0);
        if (g > 0 && (!board_pin_is_rtc(g) || board_reserved_reason(g))) {
            snprintf(s_err, sizeof(s_err), "pump_guard: %s on GPIO%d, but the ULP needs RTC pins GPIO1-18, 21", ROLES[k], g);
            return s_err;
        }
        for (int j = 0; j < k; j++) {
            if (g > 0 && g == (int)num(m, ROLES[j], 0)) {
                snprintf(s_err, sizeof(s_err), "pump_guard: GPIO%d used for %s and %s", g, ROLES[j], ROLES[k]);
                return s_err;
            }
        }
    }
    cJSON *lv = cJSON_GetObjectItem(m->p, "level");
    cJSON *ls = cJSON_GetObjectItem(lv, "signal");
    if (cJSON_IsString(ls) && ls->valuestring[0]) {
        int k = -1;
        for (int i = 0; i < c->nsignals; i++) if (!strcmp(c->signals[i].id, ls->valuestring)) k = i;
        if (k < 0 || !c->signals[k].is_value) return "pump_guard: level needs a number signal";
    }
    return NULL;
}

static void build(const mod_cfg_t *m, pump_config_t *cfg, pump_pins_t *pins)
{
    memset(cfg, 0, sizeof(*cfg));
    cJSON *mode = cJSON_GetObjectItem(m->p, "mode");
    cfg->mode = cJSON_IsString(mode) && !strcmp(mode->valuestring, "off") ? MODE_OFF : MODE_AUTO;
    cfg->debounce_ms = (uint32_t)num(m, "debounce_ms", 300);
    cfg->check_ms = (uint32_t)(num(m, "check_s", 60) * 1000);
    cfg->max_run_ms = (uint32_t)(num(m, "max_run_s", 0) * 1000);
    cfg->pause_ms = (uint32_t)(num(m, "pause_s", 1800) * 1000);
    cJSON *lv = cJSON_GetObjectItem(m->p, "level");
    cJSON *ls = cJSON_GetObjectItem(lv, "signal");
    if (cJSON_IsString(ls) && ls->valuestring[0]) {
        cJSON *mn = cJSON_GetObjectItem(lv, "min"), *dl = cJSON_GetObjectItem(lv, "delay_s");
        /* the ULP compares integers: the signal's value is fed x1000 */
        cfg->adc_min_mv = cJSON_IsNumber(mn) && mn->valuedouble > 0 ? (uint32_t)(mn->valuedouble * 1000) : 0;
        cfg->adc_delay_ms = (uint32_t)((cJSON_IsNumber(dl) ? dl->valuedouble : 5) * 1000);
    }
    memset(pins, 0, sizeof(*pins));
    pins->pressure = (uint32_t)num(m, "pressure", 0);
    pins->button = (uint32_t)num(m, "button", 0);
    pins->pump = (uint32_t)num(m, "pump", 0);
    pins->state = (uint32_t)num(m, "state", 0);
    uint32_t f = 0;
    if (flag(m, "pressure_active_high", false)) f |= PF_PRESSURE_HIGH;
    if (flag(m, "button_active_high", false)) f |= PF_BUTTON_HIGH;
    if (flag(m, "state_active_high", false)) f |= PF_STATE_HIGH;
    if (flag(m, "pump_active_low", false)) f |= PF_PUMP_LOW;
    cJSON *pull = cJSON_GetObjectItem(m->p, "pull");
    static const char *const in[3] = {"pressure", "button", "state"};
    for (int k = 0; k < 3; k++) {
        cJSON *v = cJSON_GetObjectItem(pull, in[k]);
        const char *s = cJSON_IsString(v) ? v->valuestring : "up";
        if (!strcmp(s, "up")) f |= 1u << (PF_PULLUP_SHIFT + k);
        if (!strcmp(s, "down")) f |= 1u << (PF_PULLDOWN_SHIFT + k);
    }
    pins->flags = f;
}

/* a ULP left by another program (pump_controller) or by a removed module */
static void halt_foreign(void)
{
    CLEAR_PERI_REG_MASK(RTC_CNTL_ULP_CP_TIMER_REG, RTC_CNTL_ULP_CP_SLP_TIMER_EN);
    SET_PERI_REG_MASK(RTC_CNTL_COCPU_CTRL_REG, RTC_CNTL_COCPU_DONE);
    SET_PERI_REG_MASK(RTC_CNTL_COCPU_CTRL_REG, RTC_CNTL_COCPU_SHUT_RESET_EN);
}

void pump_mod_init(void) {}

void pump_mod_apply(const cfg_t *c, const mod_cfg_t *m)
{
    s_m = m;
    s_level_sig = -1;
    if (!m) {
        if (s_started) {
            ulp_link_stop();
            s_started = false;
            uint32_t g[4] = {s_last_pins.pressure, s_last_pins.button, s_last_pins.pump, s_last_pins.state};
            for (int k = 0; k < 4; k++) {
                if (!g[k]) continue;
                if (rtc_gpio_is_valid_gpio(g[k])) { rtc_gpio_hold_dis(g[k]); rtc_gpio_deinit(g[k]); }
                gpio_reset_pin(g[k]);   /* the pump output goes off */
            }
            ESP_LOGW(TAG, "pump module removed: ULP stopped");
        } else {
            halt_foreign();
        }
        memset(&s_st, 0, sizeof(s_st));
        return;
    }
    pump_config_t cfg;
    pump_pins_t pins;
    build(m, &cfg, &pins);
    cJSON *ls = cJSON_GetObjectItem(cJSON_GetObjectItem(m->p, "level"), "signal");
    for (int i = 0; cJSON_IsString(ls) && i < c->nsignals; i++) if (!strcmp(c->signals[i].id, ls->valuestring)) s_level_sig = i;
    s_last_pins = pins;
    if (!s_started) {
        bool attached = ulp_link_start(&cfg, &pins);
        s_started = true;
        ESP_LOGI(TAG, "pump guard %s (pump GPIO%u)", attached ? "attached to the running ULP" : "started", (unsigned)pins.pump);
    } else {
        ulp_link_set_pins(&pins);
        ulp_link_set_config(&cfg);
    }
}

void pump_mod_tick(uint32_t dt)
{
    if (!s_m) return;
    if ((s_poll_ms += dt) >= 100) {
        s_poll_ms = 0;
        ulp_link_status(&s_st);
    }
    if (s_level_sig >= 0 && (s_feed_ms += dt) >= 500) {
        s_feed_ms = 0;
        float v = sig_value(s_level_sig);
        ulp_link_feed_adc(v > 0 ? (uint32_t)(v * 1000) : 0);
    }
}

float pump_mod_out(int i)
{
    const pump_status_t *s = &s_st;
    switch (i) {
    case 0: return s->pump_on;
    case 1: return (s->inputs & IN_PRESSURE_OK) != 0;
    case 2: return (s->inputs & IN_FORCE_BTN) != 0;
    case 3: return (s->inputs & IN_STATE_ON) != 0;
    case 4: return s->phase == PHASE_RUN;
    case 5: return s->phase == PHASE_STOPPED;
    case 6: return s->active.mode == MODE_AUTO;
    case 7: return s->alive;
    case 8: return s->low_level_ms > 0;
    case 9: {
        if (s->phase != PHASE_RUN) return 0;
        uint32_t left = s->active.check_ms > s->no_pressure_ms ? s->active.check_ms - s->no_pressure_ms : 0;
        return (s->inputs & IN_PRESSURE_OK) ? 0 : left / 1000.0f;
    }
    case 10: return s->pause_left_ms / 1000.0f;
    case 11: return s->phase_ms / 1000.0f;
    case 12: return (float)s->starts;
    case 13: return (float)s->dry_count;
    case 14: return (float)s->low_count;
    case 15: return s->total_on_s / 3600.0f;
    }
    return 0;
}

const char *pump_mod_cmd(const char *action, cJSON *args)
{
    if (!s_m) return "no pump module";
    esp_err_t e;
    if (!strcmp(action, "start")) e = ulp_link_command(CMD_START, 0);
    else if (!strcmp(action, "stop")) e = ulp_link_command(CMD_STOP, 0);
    else if (!strcmp(action, "auto") || !strcmp(action, "off")) {
        pump_config_t cfg;
        pump_pins_t pins;
        build(s_m, &cfg, &pins);
        cfg.mode = !strcmp(action, "auto") ? MODE_AUTO : MODE_OFF;
        e = ulp_link_set_config(&cfg);   /* until the preset is applied again */
    } else return "pump: start / stop / auto / off";
    if (e == ESP_ERR_INVALID_STATE) return "refused: mode is OFF";
    return e == ESP_OK ? NULL : "ULP did not answer";
}

cJSON *pump_mod_info_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "phase", ulp_phase_str(s_st.phase));
    cJSON_AddStringToObject(o, "start_reason", ulp_start_str(s_st.start_reason));
    cJSON_AddStringToObject(o, "stop_reason", ulp_stop_str(s_st.stop_reason));
    cJSON_AddStringToObject(o, "mode", ulp_mode_str(s_st.active.mode));
    cJSON_AddBoolToObject(o, "attached_after_reboot", ulp_link_attached());
    cJSON_AddBoolToObject(o, "adc_fresh", s_st.adc_fresh);
    cJSON_AddNumberToObject(o, "check_s", s_st.active.check_ms / 1000.0);
    cJSON_AddNumberToObject(o, "pause_s", s_st.active.pause_ms / 1000.0);
    cJSON_AddNumberToObject(o, "max_run_s", s_st.active.max_run_ms / 1000.0);
    cJSON_AddNumberToObject(o, "uptime_ms", s_st.uptime_ms);
    return o;
}
