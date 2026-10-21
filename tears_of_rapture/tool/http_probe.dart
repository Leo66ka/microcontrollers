// ignore_for_file: avoid_print
// Quick check of the app's HTTP link without the macOS app sandbox:
//   dart run tool/http_probe.dart 192.168.0.21
import 'package:tears_of_rapture/src/link/http_link.dart';

Future<void> main(List<String> args) async {
  final link = HttpLink(args.isEmpty ? 'tor-4b59a2.local' : args.first);
  try {
    final info = await link.request('info');
    print('OK: ${(info as Map)['id']} wifi=${info['wifi']['ip']}');
    final st = await link.request('status');
    print('status: pump=${(st as Map)['pump_on']}');
  } catch (e) {
    print('FAILED: $e');
  } finally {
    await link.close();
  }
}
