import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/hw_models.dart';
import 'package:tears_of_rapture/src/ui/pins_card.dart';
import 'package:tears_of_rapture/src/ui/signal_card.dart';

// Fixtures are real replies of the controllers (pump 0.9.2, zap 0.3.0).
Map<String, dynamic> _fx(String name) =>
    jsonDecode(File('test/fixtures/$name.json').readAsStringSync())
        as Map<String, dynamic>;

Future<void> _pump(WidgetTester t, Widget w) async {
  t.view.physicalSize = const Size(390 * 3, 3000 * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  await t.pumpWidget(
    MaterialApp(
      home: Scaffold(body: SingleChildScrollView(child: w)),
    ),
  );
}

void main() {
  test('pump pin map', () {
    final m = PinMap.fromJson(_fx('pins_pump'));
    final p = m.pump;
    expect(p.pressure, 14);
    expect(p.pump, 15);
    expect(p.pull('pressure'), 'up');
    expect(m.usesOf(14).single.fn, 'pressure');
    expect(m.role('ulp'), contains(21));
    expect(m.role('ulp'), isNot(contains(19)));
    expect(m.oled.sda, 11);
    expect(m.pin(0)?.reserved, isNotNull);
  });

  test('zap pin map with a BOOT button', () {
    final m = PinMap.fromJson(_fx('pins_zap'));
    expect(m.buttons, hasLength(4));
    expect(m.buttons.first.used, isTrue);
    expect(m.buttons.first.pin, 0);
    expect(m.usesOf(0).single.fn, 'btn0');
    expect(m.role('input'), contains(0));
    expect(m.role('adc'), [1, 2, 3, 4, 5, 6, 7, 8, 9, 10]);
  });

  test('net live + signal words', () {
    final n = NetLive.fromJson(_fx('net_live'));
    expect(n.connected, isTrue);
    expect(n.history, isNotEmpty);
    expect(n.internet.checked, isTrue);
    expect(signalWords(-50).bars, 4);
    expect(signalWords(-70).bars, 2);
    expect(signalWords(-90).bars, 0);
    expect(signalWords(null).label, 'нет сигнала');
  });

  test('pin picker disables occupied pins', () {
    final m = PinMap.fromJson(_fx('pins_pump'));
    final items = pinItems(m, [10, 13, 14, 16], own: {'button'}, current: 10);
    final byPin = {for (final i in items) i.value: i};
    expect(byPin[10]!.enabled, isTrue); // own pin
    expect(byPin[14]!.enabled, isFalse); // pressure
    expect(byPin[16]!.enabled, isTrue); // free
  });

  testWidgets('pins card renders for pump and zap at phone width', (t) async {
    for (final (fx, project) in [
      ('pins_pump', 'pump_controller'),
      ('pins_zap', 'zap_wizzarding'),
    ]) {
      final d = PumpDevice('tor-test')..pins = PinMap.fromJson(_fx(fx));
      await _pump(t, PinsCard(device: d, run: (job, [done]) => job()));
      expect(find.text('Пины'), findsOneWidget);
      expect(find.text('Применить'), findsOneWidget);
      expect(t.takeException(), isNull, reason: project);
    }
  });

  testWidgets('signal card without a link shows an error, no crash', (t) async {
    final d = PumpDevice('tor-test');
    await _pump(t, SignalCard(device: d));
    await t.pump(const Duration(milliseconds: 100));
    expect(find.text('Сигнал Wi-Fi и интернет'), findsOneWidget);
    await t.pumpWidget(const SizedBox()); // stops the timer
  });
}
