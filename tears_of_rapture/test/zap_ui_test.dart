import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/models.dart';
import 'package:tears_of_rapture/src/ui/device_page.dart';
import 'package:tears_of_rapture/src/ui/zap_view.dart';
import 'package:tears_of_rapture/src/zap_models.dart';

Map<String, dynamic> _ch(
  int id,
  String name,
  int pin,
  String prio, {
  bool on = true,
  bool shed = false,
  int timer = 0,
}) => {
  'id': id,
  'name': name,
  'pin': pin,
  'active_low': id.isOdd,
  'priority': prio,
  'schedule': {'enabled': id == 2, 'on': '22:00', 'off': '06:00'},
  'on': on,
  'requested': on || shed,
  'manual': on,
  'source': timer > 0 ? 'timer' : 'manual',
  'timer_left_ms': timer,
  'shed': shed,
};

PumpDevice _zap({String shed = 'low'}) => PumpDevice('tor-61b550')
  ..info = DeviceInfo.fromJson(const {
    'id': 'tor-61b550',
    'name': 'Solar Shed',
    'project': 'zap_wizzarding',
    'fw': '0.1.0',
    'model': 'lolin_s2_mini_zap',
    'wifi': {
      'connected': true,
      'ip': '192.168.0.22',
      'ssid': 'HomeNet',
      'saved': [],
      'max_saved': 5,
    },
  })
  ..zapStatus = ZapStatus.fromJson({
    'power': {'mv': 11840, 'shed': shed, 'adc_pin': 1},
    'channels': [
      _ch(0, 'Inverter', 2, 'absolute'),
      _ch(1, 'Boiler', 3, 'low', on: false, shed: true),
      _ch(2, 'Garden light', 4, 'high', timer: 600000),
    ],
    'time': 1792519592,
    'usb': 0,
    'screen_on': true,
    'main_uptime_ms': 5000,
  })
  ..zapConfig = ZapConfig.fromJson({
    'channels': [
      _ch(0, 'Inverter', 2, 'absolute'),
      _ch(1, 'Boiler', 3, 'low'),
      _ch(2, 'Garden light', 4, 'high'),
    ],
    'power': {
      'adc_pin': 1,
      'divider': 11,
      'low_mv': 12000,
      'high_mv': 11500,
      'hyst_mv': 500,
      'delay_ms': 10000,
    },
    'allowed_pins': [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 13, 14, 15, 16, 17, 18, 21],
    'adc_pins': [1, 2, 3, 4, 5, 6, 7, 8, 9, 10],
    'max_channels': 8,
    'inverter': {
      'mode': 'sim',
      'tx_pin': 17,
      'rx_pin': 18,
      'poll': true,
      'interval_ms': 2000,
      'check_crc': true,
      'uart_pins': [
        1,
        2,
        3,
        4,
        5,
        6,
        7,
        8,
        9,
        10,
        13,
        14,
        15,
        16,
        17,
        18,
        21,
        33,
        34,
        35,
        36,
        37,
        38,
        39,
        40,
      ],
    },
  });

void main() {
  for (final size in [const Size(1400, 1000), const Size(390, 844)]) {
    testWidgets('zap controller screens at ${size.width.toInt()}px', (
      tester,
    ) async {
      tester.view.physicalSize = size;
      tester.view.devicePixelRatio = 1;
      final d = _zap();
      expect(d.isZap, isTrue);
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(body: DeviceView(device: d)),
        ),
      );
      await tester.pump(const Duration(milliseconds: 100));

      // the toggle buttons (control, settings) and the power card title
      expect(find.text('Питание'), findsWidgets);
      expect(find.text('11.84 В'), findsOneWidget);
      expect(
        find.text('Насос'),
        findsNothing,
      ); // pump cards are not shown for zap

      // channel editor opens (lastOnline is null -> buttons disabled), so open the dialog directly
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(body: ZapChannelTestHost(device: d)),
        ),
      );
      await tester.pump(const Duration(milliseconds: 300));
      expect(find.text('Приоритет'), findsOneWidget);
      expect(find.text('абсолютный'), findsWidgets);

      await tester.pumpWidget(const SizedBox());
      d.dispose();
      tester.view.reset();
    });
  }
}
