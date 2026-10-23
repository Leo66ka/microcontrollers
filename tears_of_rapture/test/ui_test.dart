import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/link/link.dart';
import 'package:tears_of_rapture/src/models.dart';
import 'package:tears_of_rapture/src/programs/library.dart';
import 'package:tears_of_rapture/src/programs/toolchain.dart';
import 'package:tears_of_rapture/src/registry.dart';
import 'package:tears_of_rapture/src/ui/device_page.dart';
import 'package:tears_of_rapture/src/ui/home_page.dart';

// Replies shaped like the real controller's (fw 0.2.0).
const _info = {
  'id': 'tor-4b59a2',
  'name': 'Pump 4b59a2',
  'model': 'lolin_s2_mini_pump',
  'fw': '0.1.0',
  'idf': 'v5.5.6',
  'build': '16:32:48',
  'reset_reason': 'software',
  'free_heap': 96888,
  'wifi': {
    'configured': true,
    'ssid': 'HomeNet',
    'connected': true,
    'ip': '192.168.1.50',
    'rssi': -48,
    'max_saved': 5,
    'saved': [
      {'ssid': 'HomeNet', 'secure': true},
      {'ssid': 'Garage', 'secure': true},
      {'ssid': 'Guest', 'secure': false},
    ],
    'ap_active': false,
    'ap_ssid': 'TOR-4b59a2',
    'ap_ip': '192.168.4.1',
    'mdns': 'tor-4b59a2.local',
  },
};

Map<String, dynamic> _status({
  bool on = true,
  String phase = 'run',
  bool pressure = true,
  int noPressure = 0,
  int shutdownIn = 0,
  int pauseLeft = 0,
  String stop = 'none',
  String start = 'power',
}) => {
  'pump_on': on,
  'phase': phase,
  'mode': 'auto',
  'inputs': {
    'pressure': pressure,
    'force_btn': false,
    'state_on': false,
    'spare_btn': true,
  },
  'phase_ms': 100000,
  'no_pressure_ms': noPressure,
  'shutdown_in_ms': shutdownIn,
  'pause_left_ms': pauseLeft,
  'start_reason': start,
  'stop_reason': stop,
  'starts': 12,
  'dry_count': 2,
  'total_on_s': 4000,
  'analog13': {'ok': true, 'raw': 5796, 'mv': 1811, 'max_raw': 8191},
  'time': 1792519592,
  'usb': 2,
  'screen_on': true,
  'ulp': {
    'alive': true,
    'heartbeat': 12382,
    'uptime_ms': 123820,
    'attached_after_reboot': true,
  },
  'main_uptime_ms': 26203,
};

const _config = {
  'mode': 'auto',
  'debounce_ms': 300,
  'check_ms': 60000,
  'max_run_ms': 3600000,
  'pause_ms': 1800000,
};

PumpDevice _device(Map<String, dynamic> status) => PumpDevice('tor-4b59a2')
  ..display = DisplayConfig.fromJson(const {
    'items': ['name', 'pump', 'bar', 'ip', 'time', 'adc13'],
    'timeout_s': 60,
    'contrast': 207,
    'log_lines': 2,
    'wake': ['pressure', 'button'],
  })
  ..screen = ScreenFrame.fromJson({
    'on': true,
    'page': 1,
    'pages': 1,
    'fb': base64Encode(List.filled(1024, 0x55)),
  })
  ..info = DeviceInfo.fromJson(_info)
  ..status = PumpStatus.fromJson(status)
  ..config = PumpConfig.fromJson(_config)
  ..activeConfig = PumpConfig.fromJson(_config)
  ..addAppLog('USB подключён')
  ..addAppLog('W (288) ulp_link: ULP survived reboot');

Future<void> _pump(WidgetTester tester, Widget w, Size size) async {
  tester.view.physicalSize = size;
  tester.view.devicePixelRatio = 1;
  await tester.pumpWidget(MaterialApp(home: Scaffold(body: w)));
  await tester.pump(const Duration(milliseconds: 100));
}

void main() {
  linkButtonsTests();
  for (final size in [const Size(1400, 1000), const Size(390, 844)]) {
    for (final variant in {
      'running': _status(),
      'no pressure': _status(
        pressure: false,
        noPressure: 20000,
        shutdownIn: 40000,
        start: 'button',
      ),
      'dry stop': _status(
        on: false,
        phase: 'stopped',
        pressure: false,
        pauseLeft: 900000,
        stop: 'no_pressure',
      ),
      'manual wait': _status(
        on: false,
        phase: 'stopped',
        pressure: false,
        stop: 'max_run',
      ),
      'mode off': _status(on: false, phase: 'mode_off'),
    }.entries) {
      testWidgets('device view ${variant.key} at ${size.width.toInt()}px', (
        tester,
      ) async {
        // every panel open, so every card is built and checked
        SharedPreferences.setMockInitialValues({
          'device_panels_pump': [
            'pump',
            'control',
            'inputs',
            'ulp',
            'screen',
            'config',
            'pins',
            'screen_settings',
            'wifi',
            'signal',
            'cloud',
            'firmware',
            'device',
            'console',
            'log',
          ],
        });
        final d = _device(variant.value);
        await _pump(tester, DeviceView(device: d), size);
        await tester.pump();
        // the toggle button and the card title
        expect(find.text('Насос'), findsWidgets);
        // scroll to the Wi-Fi card
        await tester.scrollUntilVisible(
          find.text('Garage'),
          300,
          scrollable: find.byType(Scrollable).first,
        );
        expect(find.text('Garage'), findsOneWidget);
        expect(find.text('Добавить сеть'), findsOneWidget);
        await tester.scrollUntilVisible(
          find.text('Гасить экран через'),
          300,
          scrollable: find.byType(Scrollable).first,
        );
        expect(find.text('Шкала до отключения'), findsOneWidget);
        // scroll through everything so every card gets laid out
        await tester.drag(
          find.byType(SingleChildScrollView).first,
          const Offset(0, -3000),
        );
        await tester.pump();
        await tester.pumpWidget(const SizedBox());
        d.dispose();
        tester.view.reset();
      });
    }

    testWidgets('home page at ${size.width.toInt()}px', (tester) async {
      final reg = DeviceRegistry();
      reg.devices['tor-4b59a2'] = _device(_status());
      await _pump(
        tester,
        HomePage(registry: reg, library: ProgramLibrary(Toolchain())),
        size,
      );
      expect(find.text('Pump 4b59a2'), findsWidgets);
      await tester.pumpWidget(const SizedBox());
      reg.dispose();
      tester.view.reset();
    });
  }
}

/// A link that is always open (for layout tests).
class _OpenLink implements ControllerLink {
  _OpenLink(this.kind);
  @override
  final LinkKind kind;
  @override
  String get address => 'test';
  @override
  bool get isOpen => true;
  @override
  Future<dynamic> request(
    String cmd, {
    Map<String, dynamic> args = const {},
    Duration timeout = const Duration(seconds: 3),
  }) => Completer<dynamic>().future; // never answers
  @override
  Future<void> close() async {}
}

void linkButtonsTests() {
  for (final w in [360.0, 390.0, 1400.0]) {
    testWidgets('header with USB, Wi-Fi and internet at ${w.toInt()}px', (
      tester,
    ) async {
      final d = _device(_status())
        ..attachWifi(_OpenLink(LinkKind.wifi))
        ..attachCloud(_OpenLink(LinkKind.cloud));
      await _pump(tester, DeviceView(device: d), Size(w, 844));
      expect(find.text('Интернет'), findsOneWidget);
      // the name keeps its width (no one-letter column)
      final name = tester.getSize(find.text('Pump 4b59a2').first);
      expect(name.width, greaterThan(80));
      await tester.pumpWidget(const SizedBox());
      await tester.pump(const Duration(seconds: 5)); // time sync timers
      d.dispose();
      tester.view.reset();
    });
  }
}
