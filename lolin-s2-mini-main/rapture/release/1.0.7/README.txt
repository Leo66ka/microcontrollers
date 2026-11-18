rapture 1.0.7 (commit ff43255), ESP-IDF 5.5.6, flash 4 MB

Changes since 1.0.5 (the version tested with the inverter on the S3 "Big ass led"):
- inverter module: the "emu" mode is gone (presets with it load as "off")
- USB log output never blocks: fixes the hang during a Wi-Fi update while the
  board is plugged into a PC that has not opened the port
- after a Wi-Fi update the new firmware has 3 min (was 1) to get Wi-Fi back

Files, for each chip (esp32s2, esp32s3, esp32c3, esp32c6):

  rapture-<chip>-1.0.7-ota.bin
      Update of a board that already runs rapture: over Wi-Fi from the app
      (POST /ota), or by cable at 0x20000. Settings and presets stay.

  rapture-<chip>-1.0.7-full.bin
      A new or erased board, by cable, at address 0x0:
        python -m esptool --chip <chip> write_flash 0x0 rapture-<chip>-1.0.7-full.bin
      It also overwrites the Wi-Fi settings (NVS). Presets (cfg area at
      0x320000) are not touched.

Only the S3 build has run on a board so far (1.0.5 with the inverter).
The S2, C3 and C6 builds compile; they have not been tried on hardware.
