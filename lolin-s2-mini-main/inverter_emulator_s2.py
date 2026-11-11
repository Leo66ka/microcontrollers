# PI18 inverter emulator for Lolin S2 Mini (MicroPython).
# Sends the replies recorded from the real inverter, in a loop, on UART TX,
# the way the inverter sends them: "^Dnnn<data><CRC hi><CRC lo><CR>".
# The original capture had broken CRC bytes and LF instead of CR, so here only the
# data is kept and CRC + CR are made fresh (the 45 frames of the firmware's "emu"
# mode up to 1.0.5). Newer version: inverter_emulator_s2_raw.py (the 2026-11-11 log
# byte for byte).
#
# Wiring: S2 GPIO17 (TX) -> RX of the board that reads the inverter, GND - GND.
from machine import UART
import time

TX_PIN = 17
BAUDRATE = 2400
LINE_DELAY_MS = 100      # between frames
REPEAT_DELAY_MS = 1000   # after the whole sequence

FRAMES = [
    "00,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
    "05",
    "05210,00000,00000",
    "2200,227,2200,500,227,5000,5000,480,460,540,408,550,540,2,02,010,0,0,1,9,0,0,0,0,1,00",
    "00,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
    "2044,501,2044,501,0183,0137,003,540,000,000,000,000,100,034,000,000,0002,0000,0000,0000,0,0,0,1,1,1,1,0",
    "05",
    "05210,00000,00000",
    "2200,227,2200,500,227,5000,5000,480,460,540,408,550,540,2,02,010,0,0,1,9,0,0,0,0,1,00",
    "00003769",
    "00007869",
    "00004440",
    "00009489",
    "00,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
    "2043,501,2043,501,0204,0143,004,540,000,000,000,000,100,034,000,000,0003,0000,0000,0000,0,0,0,1,1,1,1,0",
    "05",
    "05210,00000,00000",
    "2200,227,2200,500,227,5000,5000,480,460,540,408,550,540,2,02,010,0,0,1,9,0,0,0,0,1,00",
    "00010477",
    "00004537",
    "00007080",
    "00004862",
    "00007616",
    "00008692",
    "2048,499,2048,499,0184,0142,003,540,000,000,000,000,100,034,000,000,0003,0000,0000,0000,0,0,0,1,1,1,1,0",
    "05",
    "05210,00000,00000",
    "2200,227,2200,500,227,5000,5000,480,460,540,408,550,540,2,02,010,0,0,1,9,0,0,0,0,1,00",
    "00,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
    "00007624",
    "00008719",
    "00010573",
    "00007915",
    "2054,499,2054,499,0184,0129,003,540,000,000,000,000,100,035,000,000,0003,0000,0000,0000,0,0,0,1,1,1,1,0",
    "05",
    "05210,00000,00000",
    "2200,227,2200,500,227,5000,5000,480,460,540,408,550,540,2,02,010,0,0,1,9,0,0,0,0,1,00",
    "00003757",
    "00004076",
    "00006799",
    "00,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
    "00008490",
    "05",
    "05210,00000,00000",
    "2200,227,2200,500,227,5000,5000,480,460,540,408,550,540,2,02,010,0,0,1,9,0,0,0,0,1,00",
]


def crc_pi18(buf):
    # CRC-16/XMODEM; bytes 0x28 '(' 0x0D CR 0x0A LF of the result are bumped by 1
    crc = 0
    for b in buf:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    hi, lo = crc >> 8, crc & 0xFF
    if hi in (0x28, 0x0D, 0x0A):
        hi += 1
    if lo in (0x28, 0x0D, 0x0A):
        lo += 1
    return bytes((hi, lo))


def frame(data):
    head = "^D{:03d}{}".format(len(data) + 3, data).encode()
    return head + crc_pi18(head) + b"\r"


packets = [frame(d) for d in FRAMES]
uart = UART(1, baudrate=BAUDRATE, bits=8, parity=None, stop=1, tx=TX_PIN)

print("PI18 emulator: {} frames, TX GPIO{}, {} 8N1".format(len(packets), TX_PIN, BAUDRATE))
cycle = 0
while True:
    cycle += 1
    for p in packets:
        uart.write(p)
        time.sleep_ms(LINE_DELAY_MS + len(p) * 10 * 1000 // BAUDRATE)   # wait for the bytes to go out too
    print("cycle", cycle, "done")
    time.sleep_ms(REPEAT_DELAY_MS)
