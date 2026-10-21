"""Build-free flasher for the Lolin S2 Mini pump controller.

Finds the board, puts it into ROM download mode without buttons
(1200 baud touch on the TinyUSB port), then writes build/ with esptool.
Run through ../flash.sh, which sets up ESP-IDF first.
"""
import os
import subprocess
import sys
import time

import serial
from serial.tools import list_ports

ESPRESSIF_VID = 0x303A
ROM_PID = 0x0002          # ROM download mode (and old ROM-console firmware)
BUILD = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'build')


def espressif_ports():
    return [p for p in list_ports.comports() if p.vid == ESPRESSIF_VID]


def wait_for(pred, timeout, what):
    t = time.time()
    while time.time() - t < timeout:
        ports = [p for p in espressif_ports() if pred(p)]
        if ports:
            return ports[0]
        time.sleep(0.2)
    sys.exit(f'Timed out waiting for {what}. Press and hold 0, tap RST, release 0, then run again.')


def main():
    ports = espressif_ports()
    if not ports:
        sys.exit('No Espressif board found on USB. Check the cable (must be a data cable).')
    port = ports[0]
    print(f'Board: {port.device}  VID:PID {port.vid:04x}:{port.pid:04x}  {port.product or ""}')

    before = 'default_reset'
    if port.pid != ROM_PID:
        print('Switching to ROM download mode (1200 baud touch)...')
        try:
            s = serial.Serial(port.device, 1200)
            time.sleep(0.2)
            s.close()
        except serial.SerialException as e:
            print(f'  (port closed early: {e})')
        port = wait_for(lambda p: p.pid == ROM_PID, 15, 'ROM download mode')
        print(f'Download mode on {port.device}')
        time.sleep(0.5)
        before = 'no_reset'

    cmd = [sys.executable, '-m', 'esptool', '--chip', 'esp32s2', '-p', port.device,
           '-b', '460800', '--before', before, '--after', 'hard_reset',
           'write_flash', '@flash_args']
    print(' '.join(cmd))
    r = subprocess.run(cmd, cwd=BUILD)
    if r.returncode != 0:
        sys.exit(r.returncode)
    print('Flashed. Waiting for the app to come back on USB...')
    p = wait_for(lambda p: p.pid != ROM_PID, 20, 'the app to start')
    print(f'App is up on {p.device}')


if __name__ == '__main__':
    main()
