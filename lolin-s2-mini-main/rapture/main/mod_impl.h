/* The two big module types live in their own files: pump_guard (ULP) and inverter (PI18). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"
#include "cfg.h"
#include "mod.h"

void pump_mod_init(void);
const char *pump_mod_check(const cfg_t *c, const mod_cfg_t *m);
int  pump_mod_gpios(const mod_cfg_t *m, int *out, int max);
void pump_mod_apply(const cfg_t *c, const mod_cfg_t *m);   /* m NULL: no pump module (ULP stopped) */
void pump_mod_tick(uint32_t dt);
int  pump_mod_out_index(const char *name);
const char *pump_mod_out_name(int i);
bool pump_mod_out_is_value(int i);
float pump_mod_out(int i);
const char *pump_mod_cmd(const char *action, cJSON *args);
cJSON *pump_mod_info_json(void);

void inv_mod_init(void);
const char *inv_mod_check(const cfg_t *c, const mod_cfg_t *m);
void inv_mod_apply(const cfg_t *c, const mod_cfg_t *m);
void inv_mod_tick(uint32_t dt);
int  inv_mod_out_index(const char *name);
const char *inv_mod_out_name(int i);
bool inv_mod_out_is_value(int i);
float inv_mod_out(int i);
const char *inv_mod_cmd(const char *action, cJSON *args);
cJSON *inv_mod_info_json(void);
/* signal i comes from the inverter's "packet" output: its value is the frame number and
 * other boards get the frames themselves ("<seq>:<base64>", inv_packet_text) */
bool inv_sig_is_packet(int i);
size_t inv_packet_text(char *out, size_t cap);   /* "" when none */
/* the last frame for people: printable as is, other bytes as \xHH */
size_t inv_packet_print(char *out, size_t cap);
#define INV_PKT_TEXT (128 * 4 + 1)   /* room for inv_packet_print */
