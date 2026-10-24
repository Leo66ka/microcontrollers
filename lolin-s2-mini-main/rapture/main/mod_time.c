/*
 * Time: weekly schedule (world time from the internet / the app), repeating
 * on/off cycle, sunrise / sunset for a place, deep sleep with wake-up by timer
 * or by an RTC pin.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "health.h"
#include "driver/gpio.h"
#include "soc/soc_caps.h"
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
#include "driver/rtc_io.h"
#endif
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "board.h"
#include "clock.h"
#include "mod_drv.h"
#include "settings.h"
#include "sig.h"

static int hhmm(const char *s)
{
    unsigned h, m;
    if (!s || sscanf(s, "%u:%u", &h, &m) != 2 || h > 23 || m > 59) return -1;
    return (int)(h * 60 + m);
}

/* local time now: minutes since midnight, weekday 1 = Monday .. 7 = Sunday */
static bool now_local(int *min, int *wday, int *sec)
{
    if (!clock_valid()) return false;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    *min = tm.tm_hour * 60 + tm.tm_min;
    *wday = tm.tm_wday == 0 ? 7 : tm.tm_wday;
    if (sec) *sec = tm.tm_sec;
    return true;
}

/* ================================================================== weekly schedule */

#define SCH_MAX 8
typedef struct {
    struct { int on, off, pulse_s; uint8_t days; } e[SCH_MAX];
    int n, en_sig, active, left_min, pulse_left_ms, last_min;
    bool on, valid;
} sch_t;

static const drv_out_t SCH_OUTS[] = {{"on", 0}, {"entry", 1}, {"minutes_left", 1}, {"clock_ok", 0}, {NULL, 0}};

static uint8_t parse_days(const char *d)
{
    if (!d || !d[0]) return 0x7F;
    uint8_t m = 0;
    for (const char *p = d; *p; p++) if (*p >= '1' && *p <= '7') m |= (uint8_t)(1 << (*p - '1'));
    return m ? m : 0x7F;
}

static const char *sch_check(const cfg_t *c, const mod_cfg_t *m)
{
    cJSON *a = cJSON_GetObjectItem(m->p, "entries"), *it;
    int n = 0;
    cJSON_ArrayForEach(it, a) {
        cJSON *on = cJSON_GetObjectItem(it, "on"), *off = cJSON_GetObjectItem(it, "off");
        if (hhmm(cJSON_IsString(on) ? on->valuestring : NULL) < 0) return "every entry needs \"on\" as HH:MM";
        if (cJSON_IsString(off) && off->valuestring[0] && hhmm(off->valuestring) < 0) return "\"off\" as HH:MM (or empty + pulse seconds)";
        n++;
    }
    if (n < 1 || n > SCH_MAX) return "1..8 entries";
    return NULL;
}

static void *sch_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    sch_t *s = drv_alloc(sizeof(sch_t));
    if (!s) DRV_ERR("no memory");
    cJSON *a = cJSON_GetObjectItem(m->p, "entries"), *it;
    cJSON_ArrayForEach(it, a) {
        if (s->n >= SCH_MAX) break;
        cJSON *on = cJSON_GetObjectItem(it, "on"), *off = cJSON_GetObjectItem(it, "off"), *d = cJSON_GetObjectItem(it, "days"),
              *p = cJSON_GetObjectItem(it, "pulse_s");
        s->e[s->n].on = hhmm(cJSON_IsString(on) ? on->valuestring : NULL);
        s->e[s->n].off = cJSON_IsString(off) && off->valuestring[0] ? hhmm(off->valuestring) : -1;
        s->e[s->n].pulse_s = cJSON_IsNumber(p) ? (int)p->valuedouble : 60;
        s->e[s->n].days = parse_days(cJSON_IsString(d) ? d->valuestring : NULL);
        s->n++;
    }
    s->en_sig = drv_signal(c, m, "enable");
    s->last_min = -1;
    return s;
}

static void sch_stop(void *st) { free(st); }

static void sch_tick(void *st, uint32_t dt)
{
    sch_t *s = st;
    int now, wd, sec;
    s->valid = now_local(&now, &wd, &sec);
    s->pulse_left_ms = s->pulse_left_ms > (int)dt ? s->pulse_left_ms - (int)dt : 0;
    if (!s->valid || (s->en_sig >= 0 && !sig_on(s->en_sig))) { s->on = s->pulse_left_ms > 0; s->active = 0; return; }
    int yday = wd == 1 ? 7 : wd - 1;
    bool on = false;
    int act = 0, left = 0;
    for (int i = 0; i < s->n; i++) {
        int a = s->e[i].on, b = s->e[i].off;
        if (b < 0) {   /* pulse at "on" */
            if (now == a && now != s->last_min && (s->e[i].days >> (wd - 1) & 1)) { s->pulse_left_ms = s->e[i].pulse_s * 1000 - sec * 1000; act = i + 1; }
            continue;
        }
        bool inside;
        if (a <= b) inside = now >= a && now < b && (s->e[i].days >> (wd - 1) & 1);
        else inside = (now >= a && (s->e[i].days >> (wd - 1) & 1)) || (now < b && (s->e[i].days >> (yday - 1) & 1));   /* over midnight */
        if (inside) {
            on = true;
            act = i + 1;
            left = ((b - now) + 1440) % 1440;
        }
    }
    s->last_min = now;
    if (s->pulse_left_ms > 0) { on = true; if (!left) left = (s->pulse_left_ms + 59999) / 60000; }
    s->on = on;
    s->active = act;
    s->left_min = left;
}

static float sch_out(void *st, int i)
{
    sch_t *s = st;
    return i == 0 ? s->on : i == 1 ? (float)s->active : i == 2 ? (float)s->left_min : s->valid;
}

static void sch_info(void *st, cJSON *o)
{
    sch_t *s = st;
    if (!s->valid) cJSON_AddStringToObject(o, "error", "время не известно: нужен интернет или подключение приложения");
}

const mod_drv_t DRV_SCHEDULE = {.type = "schedule", .outs = SCH_OUTS, .check = sch_check, .start = sch_start, .stop = sch_stop, .tick = sch_tick, .out = sch_out, .info = sch_info};

/* ================================================================== repeating cycle */

typedef struct {
    uint32_t on_ms, off_ms, t;
    int en_sig;
    bool on, start_on, was_en;
} cyc_t;

static const drv_out_t CYC_OUTS[] = {{"on", 0}, {"left_s", 1}, {NULL, 0}};

static void *cyc_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    cyc_t *s = drv_alloc(sizeof(cyc_t));
    if (!s) DRV_ERR("no memory");
    s->on_ms = (uint32_t)(fmax(0.1, drv_num(m, "on_s", 10)) * 1000);
    s->off_ms = (uint32_t)(fmax(0.1, drv_num(m, "off_s", 50)) * 1000);
    s->start_on = drv_bool(m, "start_on", true);
    s->en_sig = drv_signal(c, m, "enable");
    s->on = s->start_on;
    return s;
}

static void cyc_stop(void *st) { free(st); }

static void cyc_tick(void *st, uint32_t dt)
{
    cyc_t *s = st;
    bool en = s->en_sig < 0 || sig_on(s->en_sig);
    if (en && !s->was_en) { s->on = s->start_on; s->t = 0; }
    s->was_en = en;
    if (!en) { s->on = false; return; }
    s->t += dt;
    if (s->t >= (s->on ? s->on_ms : s->off_ms)) { s->on = !s->on; s->t = 0; }
}

static float cyc_out(void *st, int i)
{
    cyc_t *s = st;
    if (i == 0) return s->on;
    uint32_t len = s->on ? s->on_ms : s->off_ms;
    return (float)((len - s->t) / 1000);
}

static void cyc_save(void *st, cJSON *o) { cyc_t *s = st; cJSON_AddBoolToObject(o, "on", s->on); cJSON_AddNumberToObject(o, "_t", s->t); }
static void cyc_restore(void *st, cJSON *o) { cyc_t *s = st; s->on = st_bool(o, "on", s->on); s->t = (uint32_t)st_num(o, "_t", 0); s->was_en = true; }

const mod_drv_t DRV_CYCLE = {.type = "cycle", .outs = CYC_OUTS, .start = cyc_start, .stop = cyc_stop, .tick = cyc_tick, .out = cyc_out, .save = cyc_save, .restore = cyc_restore};

/* ================================================================== sunrise / sunset */

typedef struct {
    double lat, lon;
    int off_rise, off_set, yday, rise, set;   /* local minutes */
    bool night, polar_day, polar_night, valid;
} sun_t;

static const drv_out_t SUN_OUTS[] = {{"night", 0}, {"day", 0}, {"sunrise_min", 1}, {"sunset_min", 1}, {"sunrise_h", 1}, {"sunset_h", 1}, {NULL, 0}};

static const char *sun_check(const cfg_t *c, const mod_cfg_t *m)
{
    double la = drv_num(m, "lat", 999), lo = drv_num(m, "lon", 999);
    if (la < -90 || la > 90 || lo < -180 || lo > 180) return "latitude -90..90 and longitude -180..180";
    return NULL;
}

static void sun_calc(sun_t *s, int yday)
{
    const double rad = M_PI / 180;
    double g = 2 * M_PI / 365 * (yday);
    double eqt = 229.18 * (0.000075 + 0.001868 * cos(g) - 0.032077 * sin(g) - 0.014615 * cos(2 * g) - 0.040849 * sin(2 * g));
    double decl = 0.006918 - 0.399912 * cos(g) + 0.070257 * sin(g) - 0.006758 * cos(2 * g) + 0.000907 * sin(2 * g)
                - 0.002697 * cos(3 * g) + 0.00148 * sin(3 * g);
    double x = cos(90.833 * rad) / (cos(s->lat * rad) * cos(decl)) - tan(s->lat * rad) * tan(decl);
    s->polar_day = x < -1;
    s->polar_night = x > 1;
    int tz = settings_get()->display.tz_offset_min;
    if (s->polar_day || s->polar_night) { s->rise = s->set = -1; return; }
    double ha = acos(x) / rad;
    s->rise = (int)lround(720 - 4 * (s->lon + ha) - eqt + tz + 1440) % 1440;
    s->set = (int)lround(720 - 4 * (s->lon - ha) - eqt + tz + 1440) % 1440;
}

static void *sun_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    sun_t *s = drv_alloc(sizeof(sun_t));
    if (!s) DRV_ERR("no memory");
    s->lat = drv_num(m, "lat", 55.75);
    s->lon = drv_num(m, "lon", 37.62);
    s->off_rise = (int)drv_num(m, "sunrise_offset_min", 0);
    s->off_set = (int)drv_num(m, "sunset_offset_min", 0);
    s->yday = -1;
    return s;
}

static void sun_tick(void *st, uint32_t dt)
{
    sun_t *s = st;
    if (!clock_valid()) { s->valid = false; return; }
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_yday != s->yday) { s->yday = tm.tm_yday; sun_calc(s, tm.tm_yday); }
    s->valid = true;
    int now = tm.tm_hour * 60 + tm.tm_min;
    if (s->polar_day) s->night = false;
    else if (s->polar_night) s->night = true;
    else {
        int r = (s->rise + s->off_rise + 1440) % 1440, st2 = (s->set + s->off_set + 1440) % 1440;
        s->night = r < st2 ? (now < r || now >= st2) : (now >= st2 && now < r);
    }
}

static float sun_out(void *st, int i)
{
    sun_t *s = st;
    switch (i) {
    case 0: return s->night;
    case 1: return s->valid && !s->night;
    case 2: return (float)s->rise;
    case 3: return (float)s->set;
    case 4: return s->rise < 0 ? -1 : s->rise / 60 + (s->rise % 60) / 100.0f;   /* 6.42 = 06:42 */
    default: return s->set < 0 ? -1 : s->set / 60 + (s->set % 60) / 100.0f;
    }
}

static void sun_info(void *st, cJSON *o)
{
    sun_t *s = st;
    char b[16];
    if (s->rise >= 0) {
        snprintf(b, sizeof(b), "%02d:%02d", s->rise / 60, s->rise % 60);
        cJSON_AddStringToObject(o, "sunrise", b);
        snprintf(b, sizeof(b), "%02d:%02d", s->set / 60, s->set % 60);
        cJSON_AddStringToObject(o, "sunset", b);
    }
    if (s->polar_day) cJSON_AddStringToObject(o, "note", "полярный день");
    if (s->polar_night) cJSON_AddStringToObject(o, "note", "полярная ночь");
    if (!s->valid) cJSON_AddStringToObject(o, "error", "время не известно");
}

const mod_drv_t DRV_SUN = {.type = "sun", .outs = SUN_OUTS, .check = sun_check, .start = sun_start, .stop = sch_stop, .tick = sun_tick, .out = sun_out, .info = sun_info};

/* ================================================================== deep sleep */

typedef struct {
    int trig, wake_g, wake_level, awake_ms, min_awake_ms;
    uint32_t sleep_s;
    bool hold;
    esp_sleep_wakeup_cause_t cause;
} slp_t;

static const drv_out_t SLP_OUTS[] = {{"woke_by_timer", 0}, {"woke_by_pin", 0}, {"awake_s", 1}, {NULL, 0}};

static const char *slp_check(const cfg_t *c, const mod_cfg_t *m) { return drv_check_gpio(m, "wake_pin", false, false, true, false); }
static int slp_gpios(const mod_cfg_t *m, int *o, int max) { return drv_add_gpio(o, 0, max, drv_gpio(m, "wake_pin")); }

static void *slp_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    slp_t *s = drv_alloc(sizeof(slp_t));
    if (!s) DRV_ERR("no memory");
    s->trig = drv_signal(c, m, "trigger");
    s->sleep_s = (uint32_t)fmax(0, drv_num(m, "sleep_s", 600));
    s->wake_g = drv_gpio(m, "wake_pin");
    s->wake_level = drv_bool(m, "wake_high", false) ? 1 : 0;
    s->min_awake_ms = (int)(fmax(10, drv_num(m, "min_awake_s", 60)) * 1000);   /* time to reach the board after a wake-up */
    s->hold = drv_bool(m, "hold_outputs", true);
    s->cause = esp_sleep_get_wakeup_cause();
    if (s->wake_g > 0) {
        gpio_config_t io = {.pin_bit_mask = 1ULL << s->wake_g, .mode = GPIO_MODE_INPUT,
                            .pull_up_en = !s->wake_level, .pull_down_en = s->wake_level};
        gpio_config(&io);
    }
    return s;
}

static void slp_go(slp_t *s, uint32_t seconds)
{
    ESP_LOGW("sleep", "deep sleep: %u s%s", (unsigned)seconds, s->wake_g > 0 ? " or wake pin" : "");
    if (seconds) esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
    if (s->wake_g > 0) {
#if SOC_PM_SUPPORT_EXT0_WAKEUP   /* S2 / S3: one RTC pin, its level */
        rtc_gpio_pullup_en(s->wake_g);
        if (s->wake_level) { rtc_gpio_pullup_dis(s->wake_g); rtc_gpio_pulldown_en(s->wake_g); }
        esp_sleep_enable_ext0_wakeup(s->wake_g, s->wake_level);
#elif SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP   /* C3: GPIO0-5, C6: GPIO0-7 */
        esp_deep_sleep_enable_gpio_wakeup(1ULL << s->wake_g, s->wake_level ? ESP_GPIO_WAKEUP_GPIO_HIGH : ESP_GPIO_WAKEUP_GPIO_LOW);
#endif
    }
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
    if (s->hold) gpio_deep_sleep_hold_en();   /* outputs keep their level (they are held already) */
#endif
    vTaskDelay(pdMS_TO_TICKS(200));           /* the last log line and replies go out */
    health_stop_watch();                      /* asleep, the main CPU does not feed the ULP */
    esp_deep_sleep_start();
}

static void slp_tick(void *st, uint32_t dt)
{
    slp_t *s = st;
    s->awake_ms += (int)dt;
    /* level: asleep while the trigger is on, but never before min_awake_s (time to reach the board) */
    if (s->trig >= 0 && sig_on(s->trig) && s->awake_ms >= s->min_awake_ms) slp_go(s, s->sleep_s);
}

static float slp_out(void *st, int i)
{
    slp_t *s = st;
    return i == 0 ? s->cause == ESP_SLEEP_WAKEUP_TIMER : i == 1 ? s->cause == ESP_SLEEP_WAKEUP_EXT0 : (float)(s->awake_ms / 1000);
}

static const char *slp_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    slp_t *s = st;
    if (strcmp(action, "sleep")) return "sleep: sleep {seconds}";
    cJSON *v = cJSON_GetObjectItem(args, "seconds");
    slp_go(s, cJSON_IsNumber(v) ? (uint32_t)v->valuedouble : s->sleep_s);
    return NULL;
}

const mod_drv_t DRV_SLEEP = {.type = "deep_sleep", .outs = SLP_OUTS, .check = slp_check, .gpios = slp_gpios, .start = slp_start, .stop = sch_stop, .tick = slp_tick, .out = slp_out, .cmd = slp_cmd};

/* ================================================================== timers (switch-style)
 * One output ("on"), like a smart plug: events at times of the week, a
 * countdown, a cycle inside a window, random on/off (presence simulation),
 * inching (auto-off). Optional target: a manual signal that follows it (and
 * changing that signal by hand changes the timer's state too).
 * After a power cut: the state comes back, events that were missed while the
 * board was off are caught up (the latest one wins), an expired countdown fires. */

#define TM_EV 16
enum { ACT_ON, ACT_OFF, ACT_TOGGLE };

typedef struct {
    struct { int at; uint8_t days, act; bool en; } ev[TM_EV];
    int nev;
    int target;
    char target_id[16];
    /* circulate / random windows */
    bool circ_en, rnd_en, inch_en;
    int circ_from, circ_to, circ_on, circ_off, rnd_from, rnd_to;
    uint8_t circ_days, rnd_days;
    int inch_ms, inch_left;
    bool circ_last, rnd_last, circ_in, rnd_in;
    /* state */
    bool on, last_target, valid;
    int64_t cd_end;          /* countdown end, epoch s (clock known) */
    int32_t cd_left_ms;      /* ...or monotonic, until the clock is known */
    uint8_t cd_act;
    int64_t seen_at;         /* epoch s of the last tick with a clock (catch-up after a power cut) */
    int last_min;
    bool caught_up;
} tm_t;

static const drv_out_t TM_OUTS[] = {{"on", 0}, {"countdown_s", 1}, {"next_event_min", 1}, {"clock_ok", 0}, {NULL, 0}};

static int act_of(const char *s) { return s && !strcmp(s, "off") ? ACT_OFF : s && !strcmp(s, "toggle") ? ACT_TOGGLE : ACT_ON; }
static const char *act_str(int a) { return a == ACT_OFF ? "off" : a == ACT_TOGGLE ? "toggle" : "on"; }

static const char *tm_check(const cfg_t *c, const mod_cfg_t *m)
{
    cJSON *a = cJSON_GetObjectItem(m->p, "events"), *it;
    int n = 0;
    cJSON_ArrayForEach(it, a) {
        cJSON *at = cJSON_GetObjectItem(it, "at");
        if (hhmm(cJSON_IsString(at) ? at->valuestring : NULL) < 0) return "every event needs \"at\" as HH:MM";
        n++;
    }
    if (n > TM_EV) return "16 events at most";
    int t = drv_signal(c, m, "target");
    if (t >= 0 && c->signals[t].src != SRC_MANUAL) return "target: a manual signal (the timer switches it)";
    return NULL;
}

static void win(const mod_cfg_t *m, const char *k, bool *en, int *from, int *to, uint8_t *days)
{
    cJSON *o = cJSON_GetObjectItem(m->p, k);
    *en = cJSON_IsTrue(cJSON_GetObjectItem(o, "enabled"));
    cJSON *f = cJSON_GetObjectItem(o, "from"), *t = cJSON_GetObjectItem(o, "to"), *d = cJSON_GetObjectItem(o, "days");
    *from = hhmm(cJSON_IsString(f) ? f->valuestring : "08:00");
    *to = hhmm(cJSON_IsString(t) ? t->valuestring : "20:00");
    *days = parse_days(cJSON_IsString(d) ? d->valuestring : NULL);
    if (*from < 0 || *to < 0) *en = false;
}

static void *tm_start(const cfg_t *c, const mod_cfg_t *m, char *err, size_t errlen)
{
    tm_t *s = drv_alloc(sizeof(tm_t));
    if (!s) DRV_ERR("no memory");
    cJSON *a = cJSON_GetObjectItem(m->p, "events"), *it;
    cJSON_ArrayForEach(it, a) {
        if (s->nev >= TM_EV) break;
        cJSON *at = cJSON_GetObjectItem(it, "at"), *d = cJSON_GetObjectItem(it, "days"), *ac = cJSON_GetObjectItem(it, "action");
        s->ev[s->nev].at = hhmm(cJSON_IsString(at) ? at->valuestring : NULL);
        s->ev[s->nev].days = parse_days(cJSON_IsString(d) ? d->valuestring : NULL);
        s->ev[s->nev].act = (uint8_t)act_of(cJSON_IsString(ac) ? ac->valuestring : "on");
        s->ev[s->nev].en = !cJSON_IsFalse(cJSON_GetObjectItem(it, "enabled"));
        if (s->ev[s->nev].at >= 0) s->nev++;
    }
    win(m, "circulate", &s->circ_en, &s->circ_from, &s->circ_to, &s->circ_days);
    cJSON *ci = cJSON_GetObjectItem(m->p, "circulate");
    s->circ_on = (int)fmax(1, cJSON_IsNumber(cJSON_GetObjectItem(ci, "on_min")) ? cJSON_GetObjectItem(ci, "on_min")->valuedouble : 10);
    s->circ_off = (int)fmax(1, cJSON_IsNumber(cJSON_GetObjectItem(ci, "off_min")) ? cJSON_GetObjectItem(ci, "off_min")->valuedouble : 50);
    win(m, "random", &s->rnd_en, &s->rnd_from, &s->rnd_to, &s->rnd_days);
    cJSON *in = cJSON_GetObjectItem(m->p, "inching");
    s->inch_en = cJSON_IsTrue(cJSON_GetObjectItem(in, "enabled"));
    cJSON *sec = cJSON_GetObjectItem(in, "seconds");
    s->inch_ms = (int)(fmax(1, cJSON_IsNumber(sec) ? sec->valuedouble : 5) * 1000);
    s->target = drv_signal(c, m, "target");
    if (s->target >= 0) {
        snprintf(s->target_id, sizeof(s->target_id), "%s", c->signals[s->target].id);
        s->on = s->last_target = sig_on(s->target);   /* until a saved state says otherwise */
    }
    const char *st = drv_str(m, "start", "last");
    if (!strcmp(st, "on")) s->on = true;
    s->last_min = -1;
    return s;
}

static void tm_set(tm_t *s, bool on)
{
    if (on && !s->on && s->inch_en) s->inch_left = s->inch_ms;
    s->on = on;
}

static void tm_act(tm_t *s, int act) { tm_set(s, act == ACT_ON ? true : act == ACT_OFF ? false : !s->on); }

/* window [from, to) on the given days, over midnight too */
static bool in_win(int from, int to, uint8_t days, int now, int wd)
{
    int yd = wd == 1 ? 7 : wd - 1;
    if (from <= to) return now >= from && now < to && (days >> (wd - 1) & 1);
    return (now >= from && (days >> (wd - 1) & 1)) || (now < to && (days >> (yd - 1) & 1));
}

static uint32_t mix(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}

/* the latest event between `from` and `to` (epoch s), -1 = none */
static int latest_event(tm_t *s, int64_t from, int64_t to, int64_t *when)
{
    int best = -1;
    *when = 0;
    for (int back = 0; back <= 7; back++) {
        time_t day = (time_t)(to - (int64_t)back * 86400);
        struct tm tm;
        localtime_r(&day, &tm);
        int wd = tm.tm_wday == 0 ? 7 : tm.tm_wday;
        tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
        int64_t midnight = (int64_t)mktime(&tm);
        for (int i = 0; i < s->nev; i++) {
            if (!s->ev[i].en || !(s->ev[i].days >> (wd - 1) & 1)) continue;
            int64_t t = midnight + s->ev[i].at * 60;
            if (t > from && t <= to && t > *when) { *when = t; best = i; }
        }
    }
    return best;
}

static void tm_tick(void *st, uint32_t dt)
{
    tm_t *s = st;
    /* the target was switched by hand (app, button): follow it */
    if (s->target >= 0) {
        bool t = sig_on(s->target);
        if (t != s->last_target && t != s->on) tm_set(s, t);
        s->last_target = t;
    }
    if (s->inch_left > 0 && (s->inch_left -= (int)dt) <= 0 && s->on) s->on = false;
    int now, wd, sec;
    s->valid = now_local(&now, &wd, &sec);
    if (!s->valid) {
        if (s->cd_left_ms > 0 && (s->cd_left_ms -= (int)dt) <= 0) { s->cd_left_ms = 0; tm_act(s, s->cd_act); }
    } else {
        int64_t t = (int64_t)time(NULL);
        if (s->cd_left_ms > 0) { s->cd_end = t + s->cd_left_ms / 1000; s->cd_left_ms = 0; }
        if (!s->caught_up) {   /* first tick with a clock after a start: catch up on missed events */
            s->caught_up = true;
            int64_t when;
            if (s->seen_at > 0 && t - s->seen_at > 60) {
                int i = latest_event(s, s->seen_at, t, &when);
                if (i >= 0) tm_act(s, s->ev[i].act);
            }
            s->last_min = now;
        }
        if (s->cd_end && t >= s->cd_end) { s->cd_end = 0; tm_act(s, s->cd_act); }
        if (now != s->last_min) {
            s->last_min = now;
            for (int i = 0; i < s->nev; i++) {
                if (s->ev[i].en && s->ev[i].at == now && (s->ev[i].days >> (wd - 1) & 1)) tm_act(s, s->ev[i].act);
            }
        }
        if (s->circ_en) {
            bool inside = in_win(s->circ_from, s->circ_to, s->circ_days, now, wd);
            int since = ((now - s->circ_from) % 1440 + 1440) % 1440;
            bool want = inside && since % (s->circ_on + s->circ_off) < s->circ_on;
            if (want != s->circ_last || inside != s->circ_in) tm_set(s, want);   /* edges only: hands stay free */
            s->circ_last = want;
            s->circ_in = inside;
        }
        if (s->rnd_en) {
            bool inside = in_win(s->rnd_from, s->rnd_to, s->rnd_days, now, wd);
            time_t tt = (time_t)t;
            struct tm tm;
            localtime_r(&tt, &tm);
            uint32_t slot = (uint32_t)(tm.tm_yday * 1440 + now) / 20;   /* 20-minute slots, random but repeatable */
            bool want = inside && (mix(slot * 2654435761u + 12345u) & 3) != 0;   /* on ~3/4 of the time */
            if (want != s->rnd_last || inside != s->rnd_in) tm_set(s, want);
            s->rnd_last = want;
            s->rnd_in = inside;
        }
        s->seen_at = t;
    }
    if (s->target >= 0 && s->on != sig_on(s->target)) {
        sig_post(s->target, s->on);   /* never sig_set here: deadlock with a preset change */
        s->last_target = s->on;
    }
}

static int next_event_min(tm_t *s)
{
    int now, wd, sec;
    if (!now_local(&now, &wd, &sec)) return -1;
    int best = -1;
    for (int d = 0; d <= 7; d++) {
        int w = (wd - 1 + d) % 7 + 1;
        for (int i = 0; i < s->nev; i++) {
            if (!s->ev[i].en || !(s->ev[i].days >> (w - 1) & 1)) continue;
            int m = d * 1440 + s->ev[i].at - now;
            if (m > 0 && (best < 0 || m < best)) best = m;
        }
    }
    return best;
}

static float tm_out(void *st, int i)
{
    tm_t *s = st;
    switch (i) {
    case 0: return s->on;
    case 1: {
        if (s->cd_left_ms > 0) return (float)(s->cd_left_ms / 1000);
        if (!s->cd_end) return 0;
        int64_t left = s->cd_end - (int64_t)time(NULL);
        return (float)(left > 0 ? left : 0);
    }
    case 2: return (float)next_event_min(s);
    default: return s->valid;
    }
}

static const char *tm_cmd(void *st, const char *action, cJSON *args, cJSON **reply)
{
    tm_t *s = st;
    if (!strcmp(action, "on") || !strcmp(action, "off") || !strcmp(action, "toggle")) { tm_act(s, act_of(action)); return NULL; }
    if (!strcmp(action, "countdown")) {
        cJSON *sec = cJSON_GetObjectItem(args, "seconds"), *a = cJSON_GetObjectItem(args, "do");
        double v = cJSON_IsNumber(sec) ? sec->valuedouble : 0;
        if (v < 0 || v > 7 * 86400) return "seconds: 0 .. 7 days (0 = cancel)";
        s->cd_act = (uint8_t)act_of(cJSON_IsString(a) ? a->valuestring : (s->on ? "off" : "on"));
        s->cd_end = 0;
        s->cd_left_ms = 0;
        if (v > 0) {
            if (clock_valid()) s->cd_end = (int64_t)time(NULL) + (int64_t)v;
            else s->cd_left_ms = (int32_t)(v * 1000);
        }
        return NULL;
    }
    return "timers: on / off / toggle / countdown {seconds, do: on|off|toggle}";
}

static void tm_info(void *st, cJSON *o)
{
    tm_t *s = st;
    cJSON_AddStringToObject(o, "countdown_do", act_str(s->cd_act));
    if (!s->valid) cJSON_AddStringToObject(o, "error", "время не известно: события по расписанию ждут часов (интернет или приложение)");
}

static void tm_save(void *st, cJSON *o)
{
    tm_t *s = st;
    cJSON_AddBoolToObject(o, "on", s->on);
    cJSON_AddNumberToObject(o, "cd_end", (double)s->cd_end);
    cJSON_AddNumberToObject(o, "cd_left", s->cd_left_ms);
    cJSON_AddNumberToObject(o, "cd_do", s->cd_act);
    cJSON_AddNumberToObject(o, "_seen", (double)s->seen_at);
}

static void tm_restore(void *st, cJSON *o)
{
    tm_t *s = st;
    s->on = st_bool(o, "on", s->on);
    s->cd_end = (int64_t)st_num(o, "cd_end", 0);
    s->cd_left_ms = (int32_t)st_num(o, "cd_left", 0);
    s->cd_act = (uint8_t)st_num(o, "cd_do", ACT_OFF);
    s->seen_at = (int64_t)st_num(o, "_seen", 0);
    s->caught_up = false;
    if (s->target >= 0) s->last_target = !s->on;   /* push the restored state to the target */
}

const mod_drv_t DRV_TIMERS = {.type = "timers", .outs = TM_OUTS, .check = tm_check, .start = tm_start, .stop = sch_stop,
                              .tick = tm_tick, .out = tm_out, .cmd = tm_cmd, .info = tm_info, .save = tm_save, .restore = tm_restore};
