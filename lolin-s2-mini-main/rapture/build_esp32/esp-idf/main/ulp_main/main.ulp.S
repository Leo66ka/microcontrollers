       
       
       
 .bss
 .global magic
magic: .long 0
 .global heartbeat
heartbeat: .long 0
 .global main_beat
main_beat: .long 0
 .global last_beat
last_beat: .long 0
 .global silent
silent: .long 0
 .global wdt_ticks
wdt_ticks: .long 0
 .global wdt_resets
wdt_resets: .long 0
 .global wdt_fired
wdt_fired: .long 0
 .global sq_io
sq_io: .long 0
 .global sq_half
sq_half: .long 0
 .global sq_cnt
sq_cnt: .long 0
 .global sq_level
sq_level: .long 0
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
 move r1, main_beat
 ld r0, r1, 0
 move r2, last_beat
 ld r3, r2, 0
 sub r3, r0, r3
 jump beat_same, eq
 st r0, r2, 0
 move r1, silent
 move r0, 0
 st r0, r1, 0
 jump square
beat_same:
 move r1, silent
 ld r0, r1, 0
 add r0, r0, 1
 jump silent_max, ov
 st r0, r1, 0
silent_max:
 move r2, wdt_ticks
 ld r2, r2, 0
 and r2, r2, 0xFFFF
 jump square, eq
 sub r2, r0, r2
 jump square, ov
 move r0, 0
 st r0, r1, 0
 move r1, wdt_resets
 ld r0, r1, 0
 add r0, r0, 1
 st r0, r1, 0
 move r1, wdt_fired
 move r0, 1
 st r0, r1, 0
 REG_WR ((((0x3ff48000 + 0x0)) - 0x3ff48000) / 4), ((31) + (1) - 1), (31), ((1) & 0xff)
 halt
square:
 move r1, sq_io
 ld r2, r1, 0
 and r2, r2, 0xFFFF
 jump done, eq
 move r1, sq_cnt
 ld r0, r1, 0
 add r0, r0, 1
 st r0, r1, 0
 move r3, sq_half
 ld r3, r3, 0
 sub r3, r0, r3
 jump done, ov
 move r0, 0
 st r0, r1, 0
 move r1, sq_level
 ld r0, r1, 0
 add r0, r0, 1
 and r0, r0, 1
 st r0, r1, 0
 sub r2, r2, 1
 lsh r2, r2, 1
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
set_high:
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 0) + (1) - 1), (14 + 0), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 1) + (1) - 1), (14 + 1), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 2) + (1) - 1), (14 + 2), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 3) + (1) - 1), (14 + 3), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 4) + (1) - 1), (14 + 4), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 5) + (1) - 1), (14 + 5), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 6) + (1) - 1), (14 + 6), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 7) + (1) - 1), (14 + 7), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 8) + (1) - 1), (14 + 8), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 9) + (1) - 1), (14 + 9), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 10) + (1) - 1), (14 + 10), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 11) + (1) - 1), (14 + 11), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 12) + (1) - 1), (14 + 12), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 13) + (1) - 1), (14 + 13), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 14) + (1) - 1), (14 + 14), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 15) + (1) - 1), (14 + 15), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 16) + (1) - 1), (14 + 16), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x4)) - 0x3ff48000) / 4), ((14 + 17) + (1) - 1), (14 + 17), ((1) & 0xff)
 jump done
set_low:
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 0) + (1) - 1), (14 + 0), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 1) + (1) - 1), (14 + 1), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 2) + (1) - 1), (14 + 2), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 3) + (1) - 1), (14 + 3), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 4) + (1) - 1), (14 + 4), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 5) + (1) - 1), (14 + 5), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 6) + (1) - 1), (14 + 6), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 7) + (1) - 1), (14 + 7), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 8) + (1) - 1), (14 + 8), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 9) + (1) - 1), (14 + 9), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 10) + (1) - 1), (14 + 10), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 11) + (1) - 1), (14 + 11), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 12) + (1) - 1), (14 + 12), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 13) + (1) - 1), (14 + 13), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 14) + (1) - 1), (14 + 14), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 15) + (1) - 1), (14 + 15), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 16) + (1) - 1), (14 + 16), ((1) & 0xff)
 jump done
 REG_WR ((((0x3ff48400 + 0x8)) - 0x3ff48000) / 4), ((14 + 17) + (1) - 1), (14 + 17), ((1) & 0xff)
 jump done
