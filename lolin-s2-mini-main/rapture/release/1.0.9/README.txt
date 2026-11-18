rapture 1.0.9, ESP-IDF 5.5.6, flash 4 MB

New in 1.0.9:
- backup MQTT broker (e.g. flespi: host mqtt.flespi.io, port 8883, user = token,
  empty password): the board moves to it while the main broker is down and tries
  the main one again every 30 minutes; the app listens on both brokers
  (cloud dialog -> "Запасной брокер")

Also in 1.0.9 (same as 1.0.8):
- classic ESP32 (ESP32-WROOM-32 DevKit): new target "esp32"
  * logs and app commands over the board's USB cable (UART0, CP2102 / CH340), 115200
  * ULP watchdog of the main CPU + "ULP square wave" module (ULP-FSM program);
    the pump guard module is not available on this chip (it needs the S2/S3 ULP)
  * touch module: not on the ESP32
- new module "lcd": character LCD HD44780 (1602, 2004), 4-bit bus, on all chips
- the app: GPIO0 can be chosen for module pins (ESP32: LCD E on GPIO0),
  ESP32 firmware files are accepted for updates (rebuild the app)

Files, for each chip (esp32, esp32s2, esp32s3, esp32c3, esp32c6):
  rapture-<chip>-1.0.9-ota.bin   update over Wi-Fi from the app (board already runs rapture)
  rapture-<chip>-1.0.9-full.bin  by cable at address 0x0 (new or erased board)

FIRST FLASH OF THE BOILER BOARD (ESP32-WROOM, now MicroPython)
The MicroPython files are saved in VS_CODE_PROJECTS\boiler_esp32wroom_192.168.0.120_2026-11-13.
The boiler stays OFF from erasing until the preset is loaded.
  1. USB cable from the board to the PC; find the COM port (Device Manager), e.g. COM5
  2. pip install esptool
  3. python -m esptool --chip esp32 -p COM5 erase_flash
       (needed: the MicroPython file system is where rapture keeps its presets)
     If it hangs on "Connecting...": hold the BOOT button until it starts.
  4. python -m esptool --chip esp32 -p COM5 -b 460800 write_flash 0x0 rapture-esp32-1.0.9-full.bin
  5. The board opens its access point (Wi-Fi setup) -> set your Wi-Fi in the app
  6. In the app: load the preset boiler_esp32_preset.json (relay 13, ACS758 on 34,
     schedule 08:30-17:00, OLED 21/22, LCD 20x4, ULP square wave on GPIO25)

Boiler preset notes:
- the schedule is in the "Бойлер" channel module (manual on/off and timer work too)
- time zone comes from the app on connect (the old MicroPython code had UTC+3 fixed)
- GPIO25 for the ULP square wave: put an LED + 330 Ohm resistor there to see the watchdog alive

Tested: S3 1.0.9 runs on "Big ass led" (backup broker flespi works).
The ESP32 build has NOT run on a board yet.
