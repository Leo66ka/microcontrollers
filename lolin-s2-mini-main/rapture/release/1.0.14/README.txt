rapture 1.0.14, ESP-IDF 5.5.6, flash 4 MB

New in 1.0.14:
- Smoother rainbow ("rainbow", "rainbow_cycle"):
  - the colour wheel of the classic NeoPixel wheel(): r+g+b stays 255, so all hues are
    equally bright (HSV made yellow, cyan and magenta twice as bright: bands on a matrix);
  - 765 colours instead of ~250;
  - frames every 10 ms instead of 30; effect speed is unchanged.
- New build "esp32s3_n16r8" for S3 boards with 8 MB octal PSRAM inside the chip
  (DevKitC-1 N16R8, N8R8). Its model is "devkit_s3_n16r8_rapture"; the app picks this
  file for it by itself.
  - The plain esp32s3 file runs on these boards too, but without PSRAM.
  - GPIO35-37 are taken by the PSRAM.
  - The flash layout stays 4 MB.
- Rollback to the previous firmware: {"cmd":"ota_rollback"} (since 1.0.13).

Files for each chip (esp32, esp32s2, esp32s3, esp32s3_n16r8, esp32c3, esp32c6):
  rapture-<chip>-1.0.14-ota.bin   update over Wi-Fi from the app (board already runs rapture)
  rapture-<chip>-1.0.14-full.bin  by cable at address 0x0 (new or erased board)

Free space in the 1.5 MB app slot: esp32 23 %, s2 7 %, c3 7 %, s3 2 %, s3_n16r8 1 %, c6 2 %.

Tested: S3 N16R8 tor-eef350 (8x8 matrix on GPIO48). Other chips are built but not yet run.
Older releases stay in release/1.0.7 ... release/1.0.13.
