/* * Data converted from D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/main/preset.json
 * (null byte appended)
 */
.data
#if !defined (__APPLE__) && !defined (__linux__)
.section .rodata.embedded
#endif

.global preset_json
preset_json:

.global _binary_preset_json_start
_binary_preset_json_start: /* for objcopy compatibility */
.byte 0x7b, 0x7d, 0x0d, 0x0a, 0x00

.global _binary_preset_json_end
_binary_preset_json_end: /* for objcopy compatibility */

.balign 4

.global preset_json_length
preset_json_length: /* not including null byte */
.long 4

#if defined (__linux__)
.section .note.GNU-stack,"",@progbits
#endif
