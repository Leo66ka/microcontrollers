rapture 1.0.11, ESP-IDF 5.5.6, flash 4 MB

New in 1.0.11:
- screens: the OLED brightness fades smoothly from "contrast" to "dim_level" over
  dim_s (it used to drop in one step after dim_s)
- screen wake: set_display "wake_on": "any" (a shown signal changed, as before) /
  "switch" (only an on/off signal flipped, e.g. a relay) / "off";
  any command from the app wakes the screens too (background polling does not)
- "lcd" module: PWM backlight on the bl pin that follows the OLED's fade
  (option "dim", on by default; plain on/off when no PWM channel is free)
- classic ESP32: no Bluetooth. Wi-Fi + BLE + TLS did not fit in RAM without PSRAM:
  the board ran out of memory and stopped answering. Free RAM now ~150 KB.
  The app reaches it over Wi-Fi, the cloud and the USB cable.
- ULP square wave: was not started when the preset came up before the ULP
  (every boot); fixed on all chips with a ULP
- update over Wi-Fi: a sender that disappears mid-upload no longer blocks the
  board's web server (gives up after 30 s without data)

Also from 1.0.9: backup MQTT broker (flespi), classic ESP32 target, "lcd" module.

Files, for each chip (esp32, esp32s2, esp32s3, esp32c3, esp32c6):
  rapture-<chip>-1.0.11-ota.bin   update over Wi-Fi from the app (board already runs rapture)
  rapture-<chip>-1.0.11-full.bin  by cable at address 0x0 (new or erased board)

Boiler board (ESP32-WROOM, 192.168.0.120, id tor-9ce774):
- runs 1.0.11 with boiler_esp32_preset.json: relay 13, ACS758 on 34,
  schedule 08:30-17:00, OLED 21/22, LCD 20x4 (backlight PWM on 23), ULP square on 25
- display settings: contrast 255, dim_s 30, dim_level 13 (5 %), timeout 0, wake_on "switch"
- it was moved from MicroPython without a cable: MicroPython wrote rapture into its
  second OTA slot. Its partition table is MicroPython's (rapture keeps presets at
  0x320000 either way). Both slots now hold rapture.
- the board does not enter download mode with its BOOT button. To go back to
  MicroPython: GPIO0 to GND while resetting, then
  esptool --chip esp32 -p COM6 write-flash 0x0 boiler_esp32_flash_4MB.bin
  (full image in VS_CODE_PROJECTS\boiler_esp32wroom_192.168.0.120_2026-11-13)

Tested: ESP32 1.0.11 on the boiler board (relay, current, LCD, OLED, ULP, cloud via flespi).
S2 / S3 / C3 / C6 1.0.11: built, not yet run on a board.
