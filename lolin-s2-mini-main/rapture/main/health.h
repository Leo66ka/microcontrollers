#pragma once
/* Keeps the board alive: key tasks report "alive", a supervisor checks them and
 * restarts the chip if one is stuck; the task watchdog (and on S2 / S3 the ULP)
 * restarts it if the supervisor itself cannot run. The reason and the last log
 * lines survive the restart and are shown in the app. */
#include <stdbool.h>
#include "cJSON.h"

typedef enum { HB_SIG, HB_DISPLAY, HB_NET, HB_FX, HB_COUNT } health_task_t;

void health_start(void);              /* early in app_main, after the log capture */
void health_beat(health_task_t t);    /* call in every loop of that task */
void health_long_job(bool on);        /* OTA: longer ULP limit while it writes */
void health_stop_watch(void);         /* deep sleep / ROM download mode: ULP must not reset */
void health_clear(void);              /* forget the last hang report */
cJSON *health_json(void);
