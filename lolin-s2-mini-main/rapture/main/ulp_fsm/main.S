/*
 * ULP-FSM program (classic ESP32): the main CPU's watchdog and a square wave.
 * The pump guard of the S2 / S3 (ULP-RISC-V, main/ulp/main.c) does not exist here.
 *
 * The ULP timer starts this program every 10 ms (one tick); it does its work and halts.
 *   - watchdog: the main CPU bumps main_beat while it is healthy. No change for
 *     wdt_ticks ticks -> software system reset (digital core only: the ULP, its
 *     memory and RTC memory survive; wdt_fired tells the main CPU why it restarted).
 *     wdt_ticks = 0: off.
 *   - square wave: sq_io = RTC IO number + 1 (0 = off), toggled every sq_half ticks.
 *     The main CPU makes that pin an RTC output first (ulp_link_fsm.c).
 *
 * The ULP-FSM registers and memory words are 16 bit: every variable lives in the
 * low half of a 32-bit word (the main CPU sees ulp_<name> & 0xFFFF).
 */
#include "soc/rtc_cntl_reg.h"
#include "soc/rtc_io_reg.h"
#include "soc/soc_ulp.h"

	.bss
	.global magic
magic:		.long 0		/* 0x5A17 once running */
	.global heartbeat
heartbeat:	.long 0
	.global main_beat
main_beat:	.long 0		/* main CPU -> ULP */
	.global last_beat
last_beat:	.long 0
	.global silent
silent:		.long 0		/* ticks since main_beat changed */
	.global wdt_ticks
wdt_ticks:	.long 0		/* main CPU -> ULP; 0 = off */
	.global wdt_resets
wdt_resets:	.long 0
	.global wdt_fired
wdt_fired:	.long 0		/* 1 = the last reset was ours (main CPU clears it) */
	.global sq_io
sq_io:		.long 0		/* main CPU -> ULP: RTC IO + 1, 0 = off */
	.global sq_half
sq_half:	.long 0		/* main CPU -> ULP: half period in ticks */
	.global sq_cnt
sq_cnt:		.long 0
	.global sq_level
sq_level:	.long 0

	.text
	.global entry
entry:
	move r1, magic
	move r0, 0x5A17
	st r0, r1, 0
	move r1, heartbeat
	ld r0, r1, 0
	add r0, r0, 1
	st r0, r1, 0

	/* ---- watchdog ---- */
	move r1, main_beat
	ld r0, r1, 0
	move r2, last_beat
	ld r3, r2, 0
	sub r3, r0, r3
	jump beat_same, eq
	st r0, r2, 0		/* last_beat = main_beat */
	move r1, silent
	move r0, 0
	st r0, r1, 0
	jump square
beat_same:
	move r1, silent
	ld r0, r1, 0
	add r0, r0, 1
	jump silent_max, ov	/* stays at 0xFFFF */
	st r0, r1, 0
silent_max:
	move r2, wdt_ticks
	ld r2, r2, 0
	and r2, r2, 0xFFFF
	jump square, eq		/* watchdog off */
	sub r2, r0, r2
	jump square, ov		/* silent < wdt_ticks */
	move r0, 0
	st r0, r1, 0		/* silent = 0 */
	move r1, wdt_resets
	ld r0, r1, 0
	add r0, r0, 1
	st r0, r1, 0
	move r1, wdt_fired
	move r0, 1
	st r0, r1, 0
	WRITE_RTC_REG(RTC_CNTL_OPTIONS0_REG, RTC_CNTL_SW_SYS_RST_S, 1, 1)
	halt

	/* ---- square wave ---- */
square:
	move r1, sq_io
	ld r2, r1, 0
	and r2, r2, 0xFFFF
	jump done, eq		/* off */
	move r1, sq_cnt
	ld r0, r1, 0
	add r0, r0, 1
	st r0, r1, 0
	move r3, sq_half
	ld r3, r3, 0
	sub r3, r0, r3
	jump done, ov		/* sq_cnt < sq_half */
	move r0, 0
	st r0, r1, 0		/* sq_cnt = 0 */
	move r1, sq_level
	ld r0, r1, 0
	add r0, r0, 1
	and r0, r0, 1
	st r0, r1, 0
	sub r2, r2, 1		/* RTC IO */
	lsh r2, r2, 1		/* 2 instructions per table entry */
	and r0, r0, 1
	jump to_low, eq
	move r3, set_high
	add r3, r3, r2
	jump r3
to_low:
	move r3, set_low
	add r3, r3, r2
	jump r3
done:
	halt

	/* one entry per RTC IO 0..17 (0..5 are input-only pins, never chosen) */
set_high:
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 0, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 1, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 2, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 3, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 4, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 5, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 6, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 7, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 8, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 9, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 10, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 11, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 12, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 13, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 14, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 15, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 16, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TS_REG, RTC_GPIO_OUT_DATA_W1TS_S + 17, 1, 1)
	jump done
set_low:
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 0, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 1, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 2, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 3, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 4, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 5, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 6, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 7, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 8, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 9, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 10, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 11, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 12, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 13, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 14, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 15, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 16, 1, 1)
	jump done
	WRITE_RTC_REG(RTC_GPIO_OUT_W1TC_REG, RTC_GPIO_OUT_DATA_W1TC_S + 17, 1, 1)
	jump done
