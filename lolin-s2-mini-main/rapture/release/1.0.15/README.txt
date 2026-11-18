rapture 1.0.15, ESP-IDF 5.5.6, flash 4 MB

New in 1.0.15:
- New module "triac": phase-angle power control of a load through a TRIAC (S2 / S3).
  - Input: zero-cross pulses from an opto detector on the mains (H11AA1, PC814 ...).
    The pulse can be active low or high; pull up / down / none.
  - The ULP measures the half period. Pulses must stay at the mains frequency
    (50 Hz +-10 % by default) for 2 s before the gate works. A missing or wrong
    pulse closes the gate at once and synchronisation starts over.
  - The half period is split into graduations (20 by default, 2 ... 200). With n of
    them open the gate pulse comes after (steps - n) graduations and lasts one.
    Gate pulse positive or negative.
  - Power 0 ... 100 % from a signal or the "set {power}" action.
    Outputs: power, level, freq, synced, losses.
  - Gate driver: MOC3021 / 3023 / 3052 (no zero-cross detector inside).
    MOC3041 / 3063 do not work with phase control.
  - Both pins must be RTC GPIO 1 ... 21. One regulator per board.
  - Power is linear in time: 25 % of graduations give about 9 % of the power,
    75 % about 91 % (resistive load).
- The ULP gets 5 KB of RTC memory instead of 4 KB.
- esp32s3_n16r8 build: 16 MB flash layout with two 3 MB app slots (was 1.5 MB).
  The preset store stays at 0x320000, so presets are kept.
  - The new layout comes only with the full file by cable. Flash it with the app
    (it keeps Wi-Fi and settings) or with esptool from flash_args. The merged full
    file written at 0x0 also clears the settings area (Wi-Fi, cloud) at 0x9000.
  - A board updated over Wi-Fi keeps its old 1.5 MB slots; the ota file still fits.
  - Only for 16 MB flash boards (N16R8). N8R8 boards: use the plain esp32s3 file.

Files for each chip (esp32, esp32s2, esp32s3, esp32s3_n16r8, esp32c3, esp32c6):
  rapture-<chip>-1.0.15-ota.bin   update over Wi-Fi from the app (board already runs rapture)
  rapture-<chip>-1.0.15-full.bin  by cable at address 0x0 (new or erased board)

Free space in the 1.5 MB app slot: esp32 22 %, s2 6 %, c3 7 %, s3 1 %, c6 1 %;
3 MB slot on s3_n16r8: 50 %.

Tested: S3 N16R8 tor-eef350, the TRIAC module with a pulse generator on the bench
(50 / 53 / 46 Hz lock, 42 / 58 Hz rejected, loss and relock). Not yet on the mains.
The same board on the 16 MB layout: flashed by cable, preset kept, update over
Wi-Fi into the second slot (0x400000) confirmed.
Older releases stay in release/1.0.7 ... release/1.0.14.
