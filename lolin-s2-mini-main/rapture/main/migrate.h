#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

/* Preset built from the settings of the program this board ran before
 * (pump_controller / zap_wizzarding), NULL if there is nothing to take over.
 * zap: manual states of channels 1..8 are written for the channel modules. */
cJSON *migrate_old_settings(uint8_t manual_out[8], bool *is_zap);
void migrate_seed_channels(const uint8_t manual[8]);
/* the same from a named program ("pump_controller" / "zap_wizzarding"), on request from the app */
cJSON *migrate_from(const char *program, uint8_t manual_out[8], bool *is_zap);
