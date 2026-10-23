/* pump_guard on chips without the ULP-RISC-V coprocessor (C3, C6): the module
 * type exists so presets stay readable, but it refuses to run. */
#include "mod_impl.h"

void pump_mod_init(void) {}
const char *pump_mod_check(const cfg_t *c, const mod_cfg_t *m)
{
    return "pump_guard runs in the ULP coprocessor: ESP32-S2 / S3 only (here: logic modules + a relay)";
}
int pump_mod_gpios(const mod_cfg_t *m, int *out, int max) { return 0; }
void pump_mod_apply(const cfg_t *c, const mod_cfg_t *m) {}
void pump_mod_tick(uint32_t dt) {}
int pump_mod_out_index(const char *name) { return -1; }
const char *pump_mod_out_name(int i) { return NULL; }
bool pump_mod_out_is_value(int i) { return false; }
float pump_mod_out(int i) { return 0; }
const char *pump_mod_cmd(const char *action, cJSON *args) { return "no ULP on this chip"; }
cJSON *pump_mod_info_json(void) { return cJSON_CreateObject(); }
