/* Constants shared by the ULP program and the main CPU. */
#pragma once

#define ULP_MAGIC    0x50554D50u   /* "PUMP" */
#define ULP_VERSION  8u            /* bump when the shared variable layout changes */

/* cfg_mode */
#define MODE_OFF     0u
#define MODE_AUTO    1u

/* cmd_code */
#define CMD_START    1u   /* start the pump now (same as the GPIO10 button) */
#define CMD_STOP     2u   /* stop now; restarts after the pause (or waits if pause = 0) */

/* phase */
#define PHASE_RUN       0u  /* pump enabled (GPIO15 = 1) */
#define PHASE_STOPPED   1u  /* pump disabled after a shutdown; restarts after pause_ms (0 = wait for a start) */
#define PHASE_MODE_OFF  2u  /* mode OFF: pump disabled, starts are refused */

/* why the pump was started (last start) */
#define START_POWER   0u   /* power on */
#define START_AUTO    1u   /* automatic restart after the pause */
#define START_BUTTON  2u   /* GPIO10 button */
#define START_APP     3u   /* app */
#define START_MODE    4u   /* mode switched back to AUTO */

/* why the pump was stopped (last stop) */
#define STOP_NONE         0u
#define STOP_NO_PRESSURE  1u   /* shutdown condition: no pressure for check_ms */
#define STOP_MAX_RUN      2u   /* ran for max_run_ms */
#define STOP_APP          3u   /* stopped from the app */
#define STOP_LOW_LEVEL    4u   /* analog level on GPIO13 below adc_min_mv for adc_delay_ms */

/* cfg_pin_flags: how each pin is wired (set from the app) */
#define PF_PRESSURE_HIGH (1u << 0)   /* pressure input active at 1 (default: active at 0) */
#define PF_BUTTON_HIGH   (1u << 1)   /* start button active at 1 */
#define PF_STATE_HIGH    (1u << 2)   /* state input active at 1 */
#define PF_PUMP_LOW      (1u << 3)   /* pump output: relay switches on at 0 */
#define PF_PULLUP_SHIFT   8          /* bits 8..10: pull-up for pressure, button, state */
#define PF_PULLDOWN_SHIFT 11         /* bits 11..13: pull-down for pressure, button, state */
#define PF_DEFAULT       (7u << PF_PULLUP_SHIFT)
#define ULP_PIN_NONE     0u          /* GPIO0 is never used: 0 = function not wired */

/* inputs bits (debounced, 1 = active) */
#define IN_PRESSURE_OK   (1u << 0)   /* GPIO14 = 0: pressure from the hydrophore switch */
#define IN_FORCE_BTN     (1u << 1)   /* GPIO10 = 0: start button */
#define IN_STATE_ON      (1u << 2)   /* GPIO8  = 0 */
/* GPIO13 is the analog input (main CPU, see analog.c) */

/* TRIAC phase control ("triac" module): cfg_tr_flags */
#define TRF_ZC_HIGH    (1u << 0)   /* zero-cross pulse is a 1 (default: a 0, opto to GND) */
#define TRF_PULLUP     (1u << 1)   /* pull-up on the zero-cross input */
#define TRF_PULLDOWN   (1u << 2)   /* pull-down on the zero-cross input */
#define TRF_GATE_LOW   (1u << 3)   /* gate pulse is a 0 (default: a 1) */

/* tr_state */
#define TR_OFF        0u   /* no pins */
#define TR_NO_SIGNAL  1u   /* no zero-cross pulses */
#define TR_SYNC       2u   /* pulses come, measuring the half period */
#define TR_LOCKED     3u   /* in step with the mains: gate pulses are on */
