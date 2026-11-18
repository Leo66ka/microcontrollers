rapture 1.0.12, ESP-IDF 5.5.6, flash 4 MB

New in 1.0.12:
- boot crash fixed: a board whose preset has a "remote" module (signal of another
  board) restarted in a loop right at power-on, before USB and Wi-Fi came up.
  The module started before its lock existed. Present in 1.0.11 and earlier:
  update such boards by cable (full image) if they no longer boot.
- "remote" module on boards with PSRAM (S2, S3): up to 48 links (was 16) and
  bigger poll buffers, so one board can read many signals from another
  (an S2 reads 22 inverter values from the S3 bot board, tor-mini1).
  Boards without PSRAM keep 16 links.
- C3 / C6: fewer Wi-Fi buffers, no A-MPDU, the broker's certificate is not kept
  after the TLS handshake (more free RAM during the cloud connection).
- C6: Bluetooth LE is in the image again. The 1.0.11 C6 file in release/1.0.11
  was built without Bluetooth by mistake (the board itself ran a build with it).
  The C6 slot is now nearly full (~24 KB free).

Files, for each chip (esp32, esp32s2, esp32s3, esp32c3, esp32c6):
  rapture-<chip>-1.0.12-ota.bin   update over Wi-Fi from the app (board already runs rapture)
  rapture-<chip>-1.0.12-full.bin  by cable at address 0x0 (new or erased board)

Free space in the 1.5 MB app slot: esp32 23 %, s2 7 %, c3 7 %, s3 2 %, c6 2 %.

Tested on boards:
- S2 tor-410422 and tor-ff1ff2: preset with pump_guard (ULP), timers and 22 remote
  modules reading tor-mini1; all online, survives reboot.
- C3 tor-11e5a8: updated over Wi-Fi from 1.0.1, settings and saved networks kept,
  cloud through the backup broker (flespi).
- esp32, S3, C6: built, not yet run on a board.

Older releases stay in release/1.0.7 ... release/1.0.11.
