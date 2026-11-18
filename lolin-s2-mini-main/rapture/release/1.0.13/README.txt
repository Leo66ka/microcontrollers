rapture 1.0.13, ESP-IDF 5.5.6, flash 4 MB

New in 1.0.13:
- going back to the previous firmware at any time: API command
  {"cmd":"ota_rollback"} boots the program that ran before the last update
  (it stays in the other app slot until the next update overwrites it).
  info -> "ota" -> "previous" shows which version that is (absent: nothing to go back to).
  The old program boots on probation: if it gets no Wi-Fi in time, the board
  returns to the new one by itself.
- everything from 1.0.12 (see release/1.0.12/README.txt): no boot crash with a
  "remote" module in the preset, 48 remote links on boards with PSRAM,
  more free RAM on C3 / C6 during TLS, Bluetooth back in the C6 image.

Files, for each chip (esp32, esp32s2, esp32s3, esp32c3, esp32c6):
  rapture-<chip>-1.0.13-ota.bin   update over Wi-Fi from the app (board already runs rapture)
  rapture-<chip>-1.0.13-full.bin  by cable at address 0x0 (new or erased board)

Free space in the 1.5 MB app slot: esp32 23 %, s2 7 %, c3 7 %, s3 2 %, c6 2 %.

Tested on boards:
- C6 tor-d001a0: 1.0.11 -> 1.0.13 over Wi-Fi, ota_rollback back to 1.0.11
  (Bluetooth, settings kept), then 1.0.13 again; cloud through the backup broker.
- esp32, S2, S3, C3: built; the same code as 1.0.12 plus the rollback command.

Older releases stay in release/1.0.7 ... release/1.0.12.
