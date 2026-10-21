import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/firmware.dart';

/// Firmware folder next to the app (renamed over time).
final _fwRoot = ['../lolin s2 mini', '../lolin-s2-mini-main'].firstWhere(
  (d) => Directory(d).existsSync(),
  orElse: () => '../lolin s2 mini',
);
final _build = '$_fwRoot/pump_controller/build';

void main() {
  final app = File('$_build/pump_controller.bin');
  final boot = File('$_build/bootloader/bootloader.bin');

  test('reads version and project from a real build', () {
    final img = FirmwareImage.parse(
      app.readAsBytesSync(),
      'pump_controller.bin',
    );
    expect(img.project, 'pump_controller');
    expect(img.version, matches(RegExp(r'^\d+\.\d+\.\d+')));
    expect(img.date, isNotEmpty);
    expect(img.idf, startsWith('v5.'));
  }, skip: app.existsSync() ? false : 'build the firmware first');

  test('rejects the bootloader', () {
    expect(
      () => FirmwareImage.parse(boot.readAsBytesSync(), 'bootloader.bin'),
      throwsFormatException,
    );
  }, skip: boot.existsSync() ? false : 'build the firmware first');

  test('rejects random files', () {
    expect(
      () => FirmwareImage.parse(
        Uint8List.fromList(List.filled(4096, 7)),
        'x.bin',
      ),
      throwsFormatException,
    );
  });
}
