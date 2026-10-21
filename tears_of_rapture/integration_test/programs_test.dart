// ignore_for_file: avoid_print
// Compiles a program with the app's toolchain and installs it:
//   flutter test integration_test/programs_test.dart -d macos
//   --dart-define=TOR_HOST=192.168.0.21   (Wi-Fi install, optional)
//   --dart-define=TOR_USB=1               (USB install through UsbFlasher, optional)
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:tears_of_rapture/src/link/http_link.dart';
import 'package:tears_of_rapture/src/link/serial_link.dart';
import 'package:tears_of_rapture/src/programs/flasher.dart';
import 'package:tears_of_rapture/src/programs/library.dart';
import 'package:tears_of_rapture/src/programs/toolchain.dart';
import 'package:tears_of_rapture/src/registry.dart';

const host = String.fromEnvironment('TOR_HOST');
const usb =
    String.fromEnvironment('TOR_USB') == '1' ||
    String.fromEnvironment('TOR_USB') == 'true';

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('build pump_controller from the library and install it', (
    tester,
  ) async {
    await tester.runAsync(() async {
      final tc = Toolchain();
      await tc.load();
      print('ESP-IDF: ${tc.idfPath}  extra PATH: ${tc.extraPath}');
      expect(await tc.check(), isTrue, reason: tc.checkError);
      print('check: ${tc.version}');

      final tmp = Directory.systemTemp.createTempSync('tor_build_');
      final lib = ProgramLibrary(tc)..root = Directory('${tmp.path}/programs');
      lib.root.createSync();
      final home = Platform.environment['HOME']!;
      final p = await lib.importFolder(
        '$home/Documents/ESP32/lolin s2 mini/pump_controller',
      );

      final t0 = DateTime.now();
      var lines = 0;
      final ok = await lib.build(p, (l) {
        lines++;
        if (l.startsWith('✓') || l.startsWith('✗') || l.contains('error')) {
          print(l);
        }
      });
      print(
        'build: $ok in ${DateTime.now().difference(t0).inSeconds} s, $lines lines',
      );
      expect(ok, isTrue);
      final img = p.readImage()!;
      print(
        'image: ${img.project} ${img.version} ${img.buildStamp} ${img.size ~/ 1024} KB',
      );

      if (host.isNotEmpty) {
        final link = HttpLink(host);
        final r = await link.uploadFirmware(img.bytes);
        print('OTA: ${r['message']} -> ${r['project']} ${r['version']}');
        await link.close();
      }

      if (usb) {
        final reg = DeviceRegistry(); // not started: no auto-connect
        final port = listSerialPorts().where((x) => x.isEspressif).first;
        final ok2 = await UsbFlasher(tc, reg).flash(
          program: p,
          portPath: port.path,
          erase: false,
          onLine: (l) => print('  usb| $l'),
          onProgress: (_) {},
        );
        expect(ok2, isTrue);
      }
      tmp.deleteSync(recursive: true);
    });
  }, timeout: const Timeout(Duration(minutes: 15)));
}
