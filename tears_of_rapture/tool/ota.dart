// ignore_for_file: avoid_print
// Firmware update over Wi-Fi from the terminal (same code path as the app):
//   dart run tool/ota.dart <ip or tor-xxxxxx.local> [path/to/pump_controller.bin]
import 'dart:io';

import 'package:tears_of_rapture/src/firmware.dart';
import 'package:tears_of_rapture/src/link/http_link.dart';

Future<void> main(List<String> args) async {
  if (args.isEmpty) {
    print('usage: dart run tool/ota.dart <host> [firmware.bin]');
    exit(2);
  }
  final path = args.length > 1 ? args[1] : '../lolin s2 mini/pump_controller/build/pump_controller.bin';
  final img = FirmwareImage.parse(File(path).readAsBytesSync(), path.split('/').last);
  print('file: ${img.version} (build ${img.buildStamp}), ${img.size ~/ 1024} KB');

  final link = HttpLink(args[0]);
  final before = await link.request('info') as Map;
  print('controller: ${before['id']} fw ${before['fw']} (build ${before['date']} ${before['build']})');

  var last = -1;
  final t0 = DateTime.now();
  final r = await link.uploadFirmware(img.bytes, onProgress: (p) {
    final pct = (p * 100).floor();
    if (pct ~/ 10 != last ~/ 10) stdout.write('$pct% ');
    last = pct;
  });
  print('\nuploaded in ${DateTime.now().difference(t0).inSeconds} s: ${r['message']}');

  final deadline = DateTime.now().add(const Duration(seconds: 120));
  await Future.delayed(const Duration(seconds: 4));
  while (DateTime.now().isBefore(deadline)) {
    try {
      final i = await link.request('info', timeout: const Duration(seconds: 2)) as Map;
      final stamp = '${i['date']} ${i['build']}';
      final ota = i['ota'] as Map;
      if (stamp == img.buildStamp && ota['state'] == 'valid') {
        print('OK: running ${i['fw']} (build $stamp), confirmed, slot ${ota['partition']}');
        exit(0);
      }
      if (stamp != img.buildStamp && ota['last_update_rolled_back'] == true) {
        print('ROLLED BACK: controller returned to ${i['fw']} (build $stamp)');
        exit(1);
      }
      print('  ... ${i['fw']} ${ota['state']}');
    } catch (_) {
      print('  ... waiting for the controller');
    }
    await Future.delayed(const Duration(seconds: 3));
  }
  print('TIMEOUT: controller did not come back');
  exit(1);
}
