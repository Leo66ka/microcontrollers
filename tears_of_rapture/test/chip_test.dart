import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/link/serial_link.dart';
import 'package:tears_of_rapture/src/models.dart';

void main() {
  test('ROM download mode of S2 and USB-Serial-JTAG of S3 are flashable', () {
    SerialPortInfo port(int pid) =>
        SerialPortInfo('/dev/cu.usbmodem1101', espressifVid, pid, null);
    expect(port(espRomPid).isBootloader, isTrue); // ESP32-S2 ROM
    expect(port(espUsbJtagPid).isBootloader, isTrue); // ESP32-S3
    expect(port(espUsbJtagPid).isUsbJtag, isTrue);
    expect(port(0x4001).isBootloader, isFalse); // running firmware (TinyUSB)
  });

  test('chip of a controller from its model', () {
    DeviceInfo info(String model) =>
        DeviceInfo.fromJson({'id': 'tor-1', 'model': model, 'wifi': {}});
    expect(info('lolin_s3_mini_zap').chipTarget, 'esp32s3');
    expect(info('lolin_s2_mini_pump').chipTarget, 'esp32s2');
    expect(info('').chipTarget, isNull);
  });
}
