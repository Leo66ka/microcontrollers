/*
 * ULP-RISC-V pump controller (ESP32-S2): dry run protection.
 *
 * The controller ENABLES the pump (GPIO15 = 1); the hydrophore's own pressure
 * switch starts and stops it. The ULP watches the pressure input:
 *
 *   - Power on: pump enabled right away.
 *   - Shutdown condition: while the pump is enabled, pressure (GPIO14 = 0) must
 *     be present or appear within check_ms. Each time pressure is seen the
 *     countdown starts over; no pressure for check_ms -> pump disabled.
 *   - Optional max_run_ms (0 = no limit): pump disabled after running that long.
 *   - After a shutdown the pump restarts by itself after pause_ms
 *     (0 = stays off until the button or the app starts it).
 *   - Button GPIO10 (pressed = 0) or the app: start now; the pump then runs
 *     until the shutdown condition is met.
 *   - Optional low level: the analog level on GPIO13 (measured by the main CPU,
 *     written to adc_mv) below adc_min_mv for adc_delay_ms -> pump disabled,
 *     like "no pressure". Ignored during runs started by the button or the app,
 *     and while the value is stale (main CPU not updating it). While the level
 *     stays low the pause after a shutdown does not run out: the pump restarts
 *     a full pause_ms after the level is back.
 *
 * Always running (also without the pump module), two more jobs:
 *   - watchdog of the main CPU: it bumps main_beat while it is healthy; no beat
 *     for cfg_wdt_ms -> the ULP resets the chip (software system reset: the ULP
 *     and RTC memory survive, wdt_fired tells the main CPU why it restarted);
 *   - square wave on cfg_sq_pin (half period cfg_sq_half_ms): shows the ULP lives.
 *
 * And the TRIAC phase control of the "triac" module (see tr_poll): it polls the
 * zero-cross input between the 10 ms ticks, a few microseconds apart.
 *
 * Runs on its own: the pump stays protected even if the main CPU hangs,
 * reboots or is being updated. The main CPU talks to it only through the
 * shared 32-bit variables below (RTC slow memory, seen as ulp_<name>).
 *
 * Pins are set from the app (cfg_pin_*, cfg_pin_flags) and re-wired on the fly.
 * Defaults (RTC GPIOs, inputs with internal pull-ups, active = 0):
 *   GPIO14  pressure switch of the hydrophore   0 = pressure
 *   GPIO10  start button                        0 = pressed
 *   GPIO15  pump enable (LED on the desk)       1 = enabled
 *   GPIO8   state input                         reported only
 *   GPIO13  analog input, read by the main CPU (not touched here)
 */
#include <stdbool.h>
#include <stdint.h>
#include "ulp_riscv_utils.h"
#include "ulp_riscv_gpio.h"
#include "soc/rtc_cntl_reg.h"
#include "../shared.h"


#define TICK_MS       10u
#define BTN_DEB_MS    50u
#define MAX_MS        86400000u   /* 24 h */

/* ---------------- main CPU -> ULP ---------------- */
volatile uint32_t cfg_mode        = MODE_AUTO;
volatile uint32_t cfg_debounce_ms = 300;
volatile uint32_t cfg_check_ms    = 60000;     /* shutdown condition: pressure within 1 min */
volatile uint32_t cfg_max_run_ms  = 0;         /* 0 = no limit */
volatile uint32_t cfg_pause_ms    = 1800000;   /* 30 min, 0 = wait for a manual start */
volatile uint32_t cfg_adc_min_mv   = 0;        /* 0 = low-level condition off */
volatile uint32_t cfg_adc_delay_ms = 5000;
/* pins (RTC GPIO 1..21 except 19/20; 0 = not wired) and their wiring, set by the
 * pump module; none until then (the ULP runs on every board, pins stay free) */
volatile uint32_t cfg_pin_pressure = 0;
volatile uint32_t cfg_pin_button   = 0;
volatile uint32_t cfg_pin_pump     = 0;
volatile uint32_t cfg_pin_state    = 0;
volatile uint32_t cfg_pin_flags    = PF_DEFAULT;
volatile uint32_t cfg_seq         = 0;         /* bump after writing cfg_* */

/* watchdog of the main CPU and the square wave (applied at once, no cfg_seq) */
volatile uint32_t cfg_wdt_ms     = 0;          /* main CPU silent this long -> chip reset; 0 = off */
volatile uint32_t main_beat      = 0;          /* bumped by the main CPU while it is healthy */
volatile uint32_t cfg_sq_pin     = 0;          /* square wave output (RTC GPIO), 0 = off */
volatile uint32_t cfg_sq_half_ms = 500;        /* half period: 500 ms = 1 Hz */

/* TRIAC phase control, set by the "triac" module (pins 0 = off) */
volatile uint32_t cfg_tr_zc_pin    = 0;        /* zero-cross pulses from the mains (opto) */
volatile uint32_t cfg_tr_gate_pin  = 0;        /* gate of the TRIAC (opto-triac) */
volatile uint32_t cfg_tr_flags     = 0;        /* TRF_* */
volatile uint32_t cfg_tr_steps     = 20;       /* graduations in a half period */
volatile uint32_t cfg_tr_half_min  = 0;        /* accepted half period, ULP cycles (main CPU */
volatile uint32_t cfg_tr_half_max  = 0;        /* measures our clock against its own) */
volatile uint32_t cfg_tr_sync      = 200;      /* good half periods in a row before the gate works */
volatile uint32_t tr_level         = 0;        /* open graduations 0..steps (0 = closed) */
volatile uint32_t tr_cyc_ms        = ULP_RISCV_CYCLES_PER_MS;   /* our nominal clock, for the main CPU */

/* analog level on GPIO13, written by the main CPU every ~250 ms */
volatile uint32_t adc_mv  = 0;
volatile uint32_t adc_seq = 0;                 /* bumped with every new value */

volatile uint32_t cmd_code = 0;                /* CMD_* */
volatile uint32_t cmd_arg  = 0;
volatile uint32_t cmd_seq  = 0;                /* bump after writing cmd_code/arg */

/* ---------------- ULP -> main CPU ---------------- */
volatile uint32_t magic       = 0;
volatile uint32_t version     = 0;
volatile uint32_t cfg_ack     = 0;
volatile uint32_t cmd_ack     = 0;
volatile uint32_t cmd_result  = 0;             /* 0 = ok, 1 = rejected */

volatile uint32_t act_mode, act_debounce_ms, act_check_ms, act_max_run_ms, act_pause_ms;
volatile uint32_t act_adc_min_mv, act_adc_delay_ms;
volatile uint32_t act_pin_pressure, act_pin_button, act_pin_pump, act_pin_state, act_pin_flags;

volatile uint32_t heartbeat      = 0;
volatile uint32_t uptime_ms      = 0;
volatile uint32_t inputs         = 0;           /* IN_* bits */
volatile uint32_t pump_on        = 0;
volatile uint32_t phase          = PHASE_RUN;   /* PHASE_* */
volatile uint32_t phase_ms       = 0;           /* time in the current phase */
volatile uint32_t no_pressure_ms = 0;           /* RUN: time without pressure (shutdown at check_ms) */
volatile uint32_t pause_left_ms  = 0;           /* STOPPED: time to the automatic restart (0 = none) */
volatile uint32_t start_reason   = START_POWER; /* START_* */
volatile uint32_t stop_reason    = STOP_NONE;   /* STOP_* */
volatile uint32_t starts         = 0;
volatile uint32_t dry_count      = 0;           /* shutdowns by the no-pressure condition */
volatile uint32_t low_level_ms   = 0;           /* RUN: time below adc_min_mv */
volatile uint32_t adc_fresh      = 0;           /* 1 = adc_mv is being updated */
volatile uint32_t low_count      = 0;           /* shutdowns by the low-level condition */
volatile uint32_t total_on_s     = 0;           /* time with the pump enabled */
volatile uint32_t wdt_resets     = 0;           /* chip resets done by the watchdog */
volatile uint32_t wdt_fired      = 0;           /* 1 = the last reset was ours (main CPU clears it) */
volatile uint32_t main_silent_ms = 0;           /* time since the last main_beat */
volatile uint32_t act_sq_pin     = 0;
volatile uint32_t tr_state       = TR_OFF;      /* TR_* */
volatile uint32_t tr_half        = 0;           /* measured half period, ULP cycles (averaged) */
volatile uint32_t tr_edges       = 0;           /* zero-cross pulses accepted */
volatile uint32_t tr_fires       = 0;           /* gate pulses sent */
volatile uint32_t tr_losses      = 0;           /* times the lock was lost (bad or missing pulse) */
volatile uint32_t tr_noise       = 0;           /* pulses too soon after the last one, ignored */
volatile uint32_t act_tr_zc_pin, act_tr_gate_pin, act_tr_flags;

/* ---------------- local state ---------------- */
typedef struct {
    uint8_t  stable;
    uint8_t  last_raw;
    uint32_t same_ms;
} debounce_t;

static uint32_t clamp(uint32_t v, uint32_t lo, uint32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static uint8_t debounce(debounce_t *d, uint8_t raw, uint32_t deb_ms)
{
    if (raw != d->last_raw) {
        d->last_raw = raw;
        d->same_ms = 0;
    } else if (d->same_ms < deb_ms) {
        d->same_ms += TICK_MS;
    }
    if (d->same_ms >= deb_ms) {
        d->stable = raw;
    }
    return d->stable;
}

static void apply_pins(void);
static void apply_config(void)
{
    uint32_t mode = cfg_mode;
    act_mode        = (mode <= MODE_AUTO) ? mode : MODE_OFF;
    act_debounce_ms = clamp(cfg_debounce_ms, 20, 10000);
    act_check_ms    = clamp(cfg_check_ms, 5000, 3600000);               /* 5 s .. 1 h */
    act_max_run_ms  = cfg_max_run_ms ? clamp(cfg_max_run_ms, 60000, MAX_MS) : 0;   /* 0 or 1 min .. 24 h */
    act_pause_ms    = cfg_pause_ms ? clamp(cfg_pause_ms, 10000, MAX_MS) : 0;       /* 0 or 10 s .. 24 h */
    act_adc_min_mv  = clamp(cfg_adc_min_mv, 0, 5000);
    act_adc_delay_ms = clamp(cfg_adc_delay_ms, 500, 3600000);
    apply_pins();
}

static uint32_t valid_pin(uint32_t p)
{
    return (p >= 1 && p <= 21 && p != 19 && p != 20) ? p : ULP_PIN_NONE;
}

static void set_pin_input(uint32_t pin, int idx, uint32_t flags)
{
    if (!pin) return;
    ulp_riscv_gpio_init((gpio_num_t)pin);
    ulp_riscv_gpio_input_enable((gpio_num_t)pin);
    ulp_riscv_gpio_output_disable((gpio_num_t)pin);
    if (flags & (1u << (PF_PULLUP_SHIFT + idx))) ulp_riscv_gpio_pullup((gpio_num_t)pin);
    else ulp_riscv_gpio_pullup_disable((gpio_num_t)pin);
    if (flags & (1u << (PF_PULLDOWN_SHIFT + idx))) ulp_riscv_gpio_pulldown((gpio_num_t)pin);
    else ulp_riscv_gpio_pulldown_disable((gpio_num_t)pin);
}

static void release_pin(uint32_t pin)
{
    if (!pin) return;
    ulp_riscv_gpio_pullup_disable((gpio_num_t)pin);
    ulp_riscv_gpio_pulldown_disable((gpio_num_t)pin);
    ulp_riscv_gpio_deinit((gpio_num_t)pin);   /* back to the digital GPIO matrix */
}

static void write_pump(uint32_t on)
{
    if (!act_pin_pump) return;
    uint32_t level = on ^ ((act_pin_flags & PF_PUMP_LOW) ? 1u : 0u);
    ulp_riscv_gpio_output_level((gpio_num_t)act_pin_pump, (uint8_t)level);
}

/* Re-wires the pins on the fly (old pins are released, the pump output keeps its state). */
static void apply_pins(void)
{
    uint32_t np = valid_pin(cfg_pin_pressure), nb = valid_pin(cfg_pin_button);
    uint32_t nu = valid_pin(cfg_pin_pump), ns = valid_pin(cfg_pin_state), nf = cfg_pin_flags;
    if (np == act_pin_pressure && nb == act_pin_button && nu == act_pin_pump && ns == act_pin_state &&
        nf == act_pin_flags) {
        return;
    }
    if (act_pin_pump && act_pin_pump != nu) {
        write_pump(0);
        release_pin(act_pin_pump);
    }
    release_pin(act_pin_pressure != np ? act_pin_pressure : 0);
    release_pin(act_pin_button != nb ? act_pin_button : 0);
    release_pin(act_pin_state != ns ? act_pin_state : 0);
    act_pin_pressure = np;
    act_pin_button = nb;
    act_pin_state = ns;
    act_pin_flags = nf;
    set_pin_input(np, 0, nf);
    set_pin_input(nb, 1, nf);
    set_pin_input(ns, 2, nf);
    if (nu && nu != act_pin_pump) {
        ulp_riscv_gpio_init((gpio_num_t)nu);
        ulp_riscv_gpio_output_enable((gpio_num_t)nu);
    }
    act_pin_pump = nu;
    write_pump(pump_on);
}

static uint8_t read_input(uint32_t pin, uint32_t active_high_flag)
{
    if (!pin) return 0;
    uint8_t lvl = ulp_riscv_gpio_get_level((gpio_num_t)pin) ? 1 : 0;
    return (act_pin_flags & active_high_flag) ? lvl : (uint8_t)!lvl;
}

/* square wave: re-wired when cfg_sq_pin changes, toggled every half period */
static uint32_t s_sq_ms, s_sq_level;
static void square_tick(void)
{
    uint32_t pin = valid_pin(cfg_sq_pin);
    if (pin == act_pin_pressure || pin == act_pin_button || pin == act_pin_pump || pin == act_pin_state ||
        pin == act_tr_zc_pin || pin == act_tr_gate_pin) {
        pin = ULP_PIN_NONE;   /* the pump has it */
    }
    if (pin != act_sq_pin) {
        if (act_sq_pin) {
            ulp_riscv_gpio_output_level((gpio_num_t)act_sq_pin, 0);
            release_pin(act_sq_pin);
        }
        if (pin) {
            ulp_riscv_gpio_init((gpio_num_t)pin);
            ulp_riscv_gpio_output_enable((gpio_num_t)pin);
        }
        act_sq_pin = pin;
        s_sq_ms = 0;
        s_sq_level = 0;
    }
    if (!act_sq_pin) return;
    uint32_t half = clamp(cfg_sq_half_ms, TICK_MS, 600000);   /* up to 50 Hz */
    s_sq_ms += TICK_MS;
    if (s_sq_ms >= half) {
        s_sq_ms = 0;
        s_sq_level ^= 1;
        ulp_riscv_gpio_output_level((gpio_num_t)act_sq_pin, (uint8_t)s_sq_level);
    }
}

/* main CPU silent for cfg_wdt_ms: reset the chip (the ULP keeps running) */
static uint32_t s_last_beat;
static void watchdog_tick(void)
{
    uint32_t b = main_beat;
    if (b != s_last_beat) {
        s_last_beat = b;
        main_silent_ms = 0;
        return;
    }
    if (main_silent_ms < 0x7FFFFFFFu) main_silent_ms += TICK_MS;
    uint32_t limit = cfg_wdt_ms;
    if (limit && main_silent_ms >= limit) {
        main_silent_ms = 0;
        wdt_resets++;
        wdt_fired = 1;
        SET_PERI_REG_MASK(RTC_CNTL_OPTIONS0_REG, RTC_CNTL_SW_SYS_RST);
    }
}

/* ---------------- TRIAC phase control ----------------
 * Each zero-cross pulse (its front) starts a half period. The half period is
 * measured and split into cfg_tr_steps graduations; with tr_level = n open, the
 * gate pulse starts after (steps - n) graduations and lasts one graduation.
 * Pulses must keep coming 1/2 period apart (within cfg_tr_half_min..max) for
 * cfg_tr_sync half periods before the gate works; one bad or missing pulse ->
 * gate closed, synchronisation starts over. */
#define TR_GUARD_CYC  (ULP_RISCV_CYCLES_PER_MS)   /* no 10 ms tick this close to a TRIAC event */

static uint32_t s_zc_prev, s_have_last, s_last_edge, s_good;
static uint32_t s_fire_pending, s_fire_at, s_gate_on, s_off_at, s_grad;

static void tr_gate(uint32_t on)
{
    s_gate_on = on;
    if (!act_tr_gate_pin) return;
    uint32_t level = on ^ ((act_tr_flags & TRF_GATE_LOW) ? 1u : 0u);
    ulp_riscv_gpio_output_level((gpio_num_t)act_tr_gate_pin, (uint8_t)level);
}

static void tr_unlock(uint32_t state)
{
    if (tr_state == TR_LOCKED && state != TR_OFF) tr_losses++;
    tr_state = state;
    s_good = 0;
    s_fire_pending = 0;
    if (s_gate_on) tr_gate(0);
}

/* re-wired when the module changes its pins (in the 10 ms tick) */
static void tr_apply(void)
{
    uint32_t zc = valid_pin(cfg_tr_zc_pin), gate = valid_pin(cfg_tr_gate_pin), fl = cfg_tr_flags;
    if (zc == act_tr_zc_pin && gate == act_tr_gate_pin && fl == act_tr_flags) return;
    tr_unlock(TR_OFF);
    if (act_tr_gate_pin) release_pin(act_tr_gate_pin);
    if (act_tr_zc_pin) release_pin(act_tr_zc_pin);
    act_tr_flags = fl;
    act_tr_zc_pin = act_tr_gate_pin = 0;
    tr_state = TR_OFF;
    if (!zc || !gate || zc == gate) return;
    ulp_riscv_gpio_init((gpio_num_t)gate);
    ulp_riscv_gpio_output_enable((gpio_num_t)gate);
    act_tr_gate_pin = gate;
    tr_gate(0);
    ulp_riscv_gpio_init((gpio_num_t)zc);
    ulp_riscv_gpio_input_enable((gpio_num_t)zc);
    ulp_riscv_gpio_output_disable((gpio_num_t)zc);
    if (fl & TRF_PULLUP) ulp_riscv_gpio_pullup((gpio_num_t)zc);
    else ulp_riscv_gpio_pullup_disable((gpio_num_t)zc);
    if (fl & TRF_PULLDOWN) ulp_riscv_gpio_pulldown((gpio_num_t)zc);
    else ulp_riscv_gpio_pulldown_disable((gpio_num_t)zc);
    act_tr_zc_pin = zc;
    s_zc_prev = 1;          /* a pulse already on at start is not a front */
    s_have_last = 0;
    tr_state = TR_NO_SIGNAL;
}

static void tr_edge(uint32_t now)
{
    uint32_t dt = now - s_last_edge, lo = cfg_tr_half_min, hi = cfg_tr_half_max;
    if (s_have_last && dt < lo / 2) {   /* contact bounce, interference */
        tr_noise++;
        return;
    }
    tr_edges++;
    uint32_t ok = s_have_last && lo && dt >= lo && dt <= hi;
    s_last_edge = now;
    s_have_last = 1;
    if (!ok) {
        if (dt <= hi * 4) tr_half = dt;   /* shows the wrong frequency (not after a long gap) */
        tr_unlock(TR_SYNC);
        return;
    }
    tr_half = s_good ? (tr_half * 7 + dt) / 8 : dt;
    if (tr_state != TR_LOCKED) {
        tr_state = TR_SYNC;
        if (++s_good < cfg_tr_sync) return;
        tr_state = TR_LOCKED;
    }
    uint32_t steps = clamp(cfg_tr_steps, 2, 200), n = tr_level;
    if (n > steps) n = steps;
    if (!n) return;
    s_grad = tr_half / steps;
    s_fire_at = now + (steps - n) * s_grad;
    s_fire_pending = 1;
}

/* the fast part: called all the time between the ticks */
static void tr_poll(uint32_t now)
{
    if (!act_tr_zc_pin) return;
    uint32_t lvl = ulp_riscv_gpio_get_level((gpio_num_t)act_tr_zc_pin) ? 1u : 0u;
    uint32_t on = (act_tr_flags & TRF_ZC_HIGH) ? lvl : !lvl;
    if (on && !s_zc_prev) tr_edge(now);
    s_zc_prev = on;
    if (s_fire_pending && (int32_t)(now - s_fire_at) >= 0) {
        s_fire_pending = 0;
        s_off_at = s_fire_at + s_grad;
        tr_gate(1);
        tr_fires++;
    }
    if (s_gate_on && (int32_t)(now - s_off_at) >= 0) tr_gate(0);
    /* no pulse for 1.5 half periods: the mains or the opto is gone */
    if (s_have_last && cfg_tr_half_max && now - s_last_edge > cfg_tr_half_max + cfg_tr_half_max / 2) {
        s_have_last = 0;
        tr_unlock(TR_NO_SIGNAL);
    }
}

/* nothing of the TRIAC is due soon: the 10 ms tick may run now */
static uint32_t tr_quiet(uint32_t now)
{
    if (tr_state != TR_LOCKED) return 1;
    if (s_fire_pending && (int32_t)(s_fire_at - now) < (int32_t)TR_GUARD_CYC) return 0;
    if (s_gate_on && (int32_t)(s_off_at - now) < (int32_t)TR_GUARD_CYC) return 0;
    return (int32_t)(s_last_edge + tr_half - now) >= (int32_t)TR_GUARD_CYC;
}

static uint32_t s_phase;
static uint32_t s_timer;     /* ms in the current phase */
static uint32_t s_no_press;  /* ms without pressure while running */
static uint32_t s_low;       /* ms below the analog minimum while running */

static void start(uint32_t why)
{
    s_phase = PHASE_RUN;
    s_timer = 0;
    s_no_press = 0;
    s_low = 0;
    start_reason = why;
    stop_reason = STOP_NONE;
    starts++;
}

static void stop(uint32_t why)
{
    s_phase = PHASE_STOPPED;
    s_timer = 0;
    stop_reason = why;
    if (why == STOP_NO_PRESSURE) dry_count++;
    if (why == STOP_LOW_LEVEL) low_count++;
}

int main(void)
{
    apply_config();
    cfg_ack = cfg_seq;
    cmd_ack = cmd_seq;

    debounce_t d_press = {0}, d_btn = {0}, d_state = {0};
    uint8_t btn_prev = 0;
    uint32_t on_frac_ms = 0;

    /* power on: pump enabled right away */
    if (act_mode == MODE_OFF) s_phase = PHASE_MODE_OFF;
    else start(START_POWER);

    tr_cyc_ms = ULP_RISCV_CYCLES_PER_MS;   /* written here, or the linker drops it */
    version = ULP_VERSION;
    magic = ULP_MAGIC;

    const uint32_t tick_cycles = TICK_MS * ULP_RISCV_CYCLES_PER_MS;
    uint32_t next = ULP_RISCV_GET_CCOUNT() + tick_cycles;

    while (1) {
        /* between the ticks: the TRIAC; a tick waits while a TRIAC event is near
         * (at most 20 ms late; later ticks catch up, the count of ticks stays right) */
        uint32_t now = ULP_RISCV_GET_CCOUNT();
        tr_poll(now);
        int32_t due = (int32_t)(now - next);
        if (due < 0) continue;
        if (!tr_quiet(now) && due < (int32_t)(2 * tick_cycles)) continue;
        next += tick_cycles;

        heartbeat++;
        uptime_ms += TICK_MS;
        watchdog_tick();
        square_tick();
        tr_apply();

        /* --- config and commands from the main CPU --- */
        uint32_t seq = cfg_seq;
        if (seq != cfg_ack) {
            apply_config();
            cfg_ack = seq;
        }

        seq = cmd_seq;
        if (seq != cmd_ack) {
            uint32_t res = 0;
            (void)cmd_arg;   /* reserved for commands with a parameter; keeps the shared variable */
            switch (cmd_code) {
            case CMD_START:
                if (act_mode == MODE_OFF) res = 1;
                else start(START_APP);
                break;
            case CMD_STOP:
                if (s_phase == PHASE_RUN) stop(STOP_APP);
                break;
            default:
                res = 1;
                break;
            }
            cmd_result = res;
            cmd_ack = seq;
        }

        /* --- inputs (pull-ups: active = 0 on the pin) --- */
        uint8_t pressure  = debounce(&d_press, read_input(act_pin_pressure, PF_PRESSURE_HIGH), act_debounce_ms);
        uint8_t btn       = debounce(&d_btn, read_input(act_pin_button, PF_BUTTON_HIGH), BTN_DEB_MS);
        uint8_t state_on  = debounce(&d_state, read_input(act_pin_state, PF_STATE_HIGH), BTN_DEB_MS);
        inputs = (uint32_t)pressure | ((uint32_t)btn << 1) | ((uint32_t)state_on << 2);

        /* --- mode --- */
        if (act_mode == MODE_OFF) {
            if (s_phase != PHASE_MODE_OFF) {
                s_phase = PHASE_MODE_OFF;
                s_timer = 0;
            }
        } else if (s_phase == PHASE_MODE_OFF) {
            start(START_MODE);
        }

        /* --- start button GPIO10: start now, runs until the shutdown condition --- */
        if (btn && !btn_prev && act_mode != MODE_OFF) {
            start(START_BUTTON);
        }
        btn_prev = btn;

        /* --- analog level freshness (main CPU writes it every ~250 ms) --- */
        static uint32_t last_adc_seq, adc_age;
        uint32_t aseq = adc_seq;
        if (aseq != last_adc_seq) {
            last_adc_seq = aseq;
            adc_age = 0;
        } else if (adc_age < 0x7FFFFFFFu) {
            adc_age += TICK_MS;
        }
        uint32_t fresh = adc_age < 2000;
        adc_fresh = fresh;

        /* --- state machine --- */
        s_timer += TICK_MS;
        uint32_t pause_left = 0;
        if (s_phase == PHASE_RUN) {
            /* shutdown condition: pressure must show up within check_ms */
            s_no_press = pressure ? 0 : s_no_press + TICK_MS;
            if (s_no_press >= act_check_ms) {
                stop(STOP_NO_PRESSURE);
            } else if (act_max_run_ms && s_timer >= act_max_run_ms) {
                stop(STOP_MAX_RUN);
            } else {
                /* low analog level: not for forced runs (button / app), not with stale data */
                bool forced = start_reason == START_BUTTON || start_reason == START_APP;
                if (act_adc_min_mv && fresh && !forced && adc_mv < act_adc_min_mv) {
                    s_low += TICK_MS;
                    if (s_low >= act_adc_delay_ms) stop(STOP_LOW_LEVEL);
                } else {
                    s_low = 0;
                }
            }
        } else if (s_phase == PHASE_STOPPED && act_pause_ms) {
            /* low analog level: the pause does not run out until the level is back,
             * then it counts in full (e.g. dark -> no start; full pause after dawn) */
            if (act_adc_min_mv && fresh && adc_mv < act_adc_min_mv) s_timer = 0;
            if (s_timer >= act_pause_ms) {
                start(START_AUTO);
            } else {
                pause_left = act_pause_ms - s_timer;
            }
        }

        /* --- output --- */
        uint32_t want = (s_phase == PHASE_RUN);
        if (want != pump_on) {
            pump_on = want;
            write_pump(want);
        }
        if (want) {
            on_frac_ms += TICK_MS;
            if (on_frac_ms >= 1000) {
                on_frac_ms -= 1000;
                total_on_s++;
            }
        }

        phase = s_phase;
        phase_ms = s_timer;
        no_pressure_ms = (s_phase == PHASE_RUN) ? s_no_press : 0;
        low_level_ms = (s_phase == PHASE_RUN) ? s_low : 0;
        pause_left_ms = pause_left;
    }
    return 0;
}
