// ignore_for_file: avoid_print
// dart run tool/mac_wifi_probe.dart [ssid]  — lists Wi-Fi networks saved on this Mac;
// with an ssid, fetches its password (macOS asks for permission).
import 'package:tears_of_rapture/src/mac_wifi.dart';

Future<void> main(List<String> args) async {
  print('device: ${await MacWifi.device()}');
  print('saved: ${await MacWifi.savedNetworks()}');
  final ssid = args.isEmpty ? 'TOR-no-such-network' : args.first;
  try {
    final p = await MacWifi.password(ssid);
    print('password for "$ssid": ${'*' * p.length} (${p.length} chars)');
  } catch (e) {
    print('password for "$ssid": $e');
  }
}
