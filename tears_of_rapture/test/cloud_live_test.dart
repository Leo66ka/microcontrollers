// Live test against a real broker, login from the environment (never a file):
//   MQTT_HOST=... MQTT_USER=... MQTT_PASS=... flutter test test/cloud_live_test.dart
// with a board (or a simulator) online as CLOUD_TEST_ID (default tor-sim001).
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/link/cloud_link.dart';

void main() {
  final env = Platform.environment;
  final cfg = CloudConfig(
    host: env['MQTT_HOST'] ?? '',
    port: int.tryParse(env['MQTT_PORT'] ?? '') ?? 8883,
    user: env['MQTT_USER'] ?? '',
    pass: env['MQTT_PASS'] ?? '',
  );
  final testId = env['CLOUD_TEST_ID'] ?? 'tor-sim001';

  test(
    'request through the broker',
    () async {
      final hub = CloudHub(cfg)..start();
      for (var i = 0; i < 100 && !hub.isOnline(testId); i++) {
        await Future.delayed(const Duration(milliseconds: 100));
      }
      expect(hub.connected, isTrue, reason: hub.error);
      expect(hub.isOnline(testId), isTrue);
      final d = await CloudLink(hub, testId).request('ping');
      expect(d, isNotNull);
      await hub.stop();
    },
    skip: cfg.isSet ? false : 'set MQTT_HOST / MQTT_USER / MQTT_PASS',
    timeout: const Timeout(Duration(seconds: 40)),
  );
}
