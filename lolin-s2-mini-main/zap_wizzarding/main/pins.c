/*
 * Pin plan of Zap Wizzarding: who uses which GPIO, and a check of a whole
 * candidate configuration before it is saved (so the app can move anything
 * anywhere, and gets a clear message when two things want the same pin).
 */
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "settings.h"
#include "inverter.h"
#include "display.h"
#include "zap.h"

typedef struct {
    int pin;
    char fn[12];
    char label[72];
} use_t;

#define MAX_USES (ZAP_MAX_CH + ZAP_MAX_BTN + 5)

static int collect(const settings_t *s, use_t *u)
{
    int n = 0;
    for (int i = 0; i < ZAP_MAX_CH; i++) {
        if (!s->ch[i].used) continue;
        u[n].pin = s->ch[i].pin;
        snprintf(u[n].fn, sizeof(u[n].fn), "ch%d", i);
        snprintf(u[n].label, sizeof(u[n].label), "Канал «%s»", s->ch[i].name);
        n++;
    }
    for (int i = 0; i < ZAP_MAX_BTN; i++) {
        if (!s->btn[i].used) continue;
        u[n].pin = s->btn[i].pin;
        snprintf(u[n].fn, sizeof(u[n].fn), "btn%d", i);
        snprintf(u[n].label, sizeof(u[n].label), "Кнопка %d", i + 1);
        n++;
    }
    if (s->power.volt_src == 0 && s->power.adc_pin) {
        u[n].pin = (int)s->power.adc_pin;
        strcpy(u[n].fn, "adc");
        strcpy(u[n].label, "Вход напряжения (АЦП)");
        n++;
    }
    if (s->inverter.mode != INV_OFF) {   /* the simulator keeps them reserved too */
        bool sim = s->inverter.mode == INV_SIM;
        u[n].pin = (int)s->inverter.tx_pin;
        strcpy(u[n].fn, "inv_tx");
        strcpy(u[n].label, sim ? "Инвертор TX (симуляция)" : "Инвертор TX");
        n++;
        u[n].pin = (int)s->inverter.rx_pin;
        strcpy(u[n].fn, "inv_rx");
        strcpy(u[n].label, sim ? "Инвертор RX (симуляция)" : "Инвертор RX");
        n++;
    }
    if (s->oled.enabled) {
        u[n].pin = (int)s->oled.sda;
        strcpy(u[n].fn, "oled_sda");
        strcpy(u[n].label, "Экран SDA");
        n++;
        u[n].pin = (int)s->oled.scl;
        strcpy(u[n].fn, "oled_scl");
        strcpy(u[n].label, "Экран SCL");
        n++;
    }
    return n;
}

static bool pin_ok_for(const use_t *u)
{
    if (!strncmp(u->fn, "ch", 2)) return zap_output_pin_ok(u->pin);
    if (!strncmp(u->fn, "btn", 3)) return u->pin == 0 || (board_pin_exists(u->pin) && !board_reserved_reason(u->pin));
    if (!strcmp(u->fn, "adc")) return board_pin_adc(u->pin) == 1;
    if (!strncmp(u->fn, "inv", 3)) return inverter_pin_allowed(u->pin);
    return board_pin_exists(u->pin) && !board_reserved_reason(u->pin);
}

static const char *pin_rule(const use_t *u)
{
    if (!strncmp(u->fn, "ch", 2)) return "GPIO1-18, 21, 33-40";
    if (!strncmp(u->fn, "btn", 3)) return "любой свободный, также GPIO0 (кнопка BOOT)";
    if (!strcmp(u->fn, "adc")) return "GPIO1-10 (ADC1)";
    if (!strncmp(u->fn, "inv", 3)) return "GPIO1-10, 13-18, 21, 33-40";
    return "свободный пин разъёма";
}

const char *zap_pins_check(const settings_t *cand)
{
    static char msg[200];
    use_t u[MAX_USES];
    int n = collect(cand, u);
    for (int i = 0; i < n; i++) {
        if (!pin_ok_for(&u[i])) {
            snprintf(msg, sizeof(msg), "%s: GPIO%d не подходит (%s)", u[i].label, u[i].pin, pin_rule(&u[i]));
            return msg;
        }
        for (int j = 0; j < i; j++) {
            if (u[i].pin == u[j].pin) {
                snprintf(msg, sizeof(msg), "GPIO%d занят: %s и %s", u[i].pin, u[j].label, u[i].label);
                return msg;
            }
        }
    }
    if (cand->inverter.mode != INV_OFF && cand->inverter.tx_pin == cand->inverter.rx_pin)
        return "Инвертор: TX и RX должны быть разными пинами";
    if (cand->oled.enabled && cand->oled.addr != 0x3C && cand->oled.addr != 0x3D) return "адрес экрана: 0x3C или 0x3D";
    return NULL;
}

static void add_list(cJSON *o, const char *key, bool (*ok)(int))
{
    cJSON *a = cJSON_AddArrayToObject(o, key);
    for (int p = 0; p <= 48; p++) {
        if (ok(p)) cJSON_AddItemToArray(a, cJSON_CreateNumber(p));
    }
}

static bool r_out(int p) { return zap_output_pin_ok(p); }
static bool r_btn(int p) { return p == 0 || (board_pin_exists(p) && !board_reserved_reason(p)); }
static bool r_adc(int p) { return board_pin_adc(p) == 1; }
static bool r_uart(int p) { return inverter_pin_allowed(p); }
static bool r_any(int p) { return board_pin_exists(p) && !board_reserved_reason(p); }

cJSON *zap_pins_json(void)
{
    const settings_t *s = settings_get();
    use_t u[MAX_USES];
    int n = collect(s, u);
    cJSON *used = cJSON_CreateArray();
    for (int i = 0; i < n; i++) board_add_use(used, u[i].pin == 0 ? -1 : u[i].pin, u[i].fn, u[i].label);
    /* GPIO0 (BOOT button) as an input: board_add_use skips pin 0, add it by hand */
    for (int i = 0; i < n; i++) {
        if (u[i].pin != 0) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "gpio", 0);
        cJSON_AddStringToObject(o, "fn", u[i].fn);
        cJSON_AddStringToObject(o, "use", u[i].label);
        cJSON_AddItemToArray(used, o);
    }
    cJSON *o = board_pins_json(used);
    cJSON *roles = cJSON_AddObjectToObject(o, "roles");
    add_list(roles, "output", r_out);
    add_list(roles, "input", r_btn);
    add_list(roles, "adc", r_adc);
    add_list(roles, "uart", r_uart);
    add_list(roles, "i2c", r_any);
    cJSON *c = cJSON_AddObjectToObject(o, "config");
    cJSON *ol = cJSON_AddObjectToObject(c, "oled");
    cJSON_AddBoolToObject(ol, "enabled", s->oled.enabled);
    cJSON_AddNumberToObject(ol, "sda", s->oled.sda);
    cJSON_AddNumberToObject(ol, "scl", s->oled.scl);
    cJSON_AddNumberToObject(ol, "addr", s->oled.addr);
    cJSON_AddBoolToObject(ol, "found", display_oled_found());
    zap_buttons_json(cJSON_AddArrayToObject(c, "buttons"));
    cJSON *inv = cJSON_AddObjectToObject(c, "inverter");
    cJSON_AddStringToObject(inv, "mode", s->inverter.mode == INV_UART ? "uart" : s->inverter.mode == INV_SIM ? "sim" : "off");
    cJSON_AddNumberToObject(inv, "tx_pin", s->inverter.tx_pin);
    cJSON_AddNumberToObject(inv, "rx_pin", s->inverter.rx_pin);
    return o;
}
