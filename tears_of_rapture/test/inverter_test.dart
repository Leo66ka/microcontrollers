import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/hw_models.dart';
import 'package:tears_of_rapture/src/ui/inverter_view.dart';
import 'package:tears_of_rapture/src/zap_models.dart';

// Real replies of zap_wizzarding 0.4.0 in simulator mode (pv_w and grid set by hand).
Map<String, dynamic> _fx(String name) =>
    jsonDecode(File('test/fixtures/$name.json').readAsStringSync())
        as Map<String, dynamic>;

PumpDevice _zap() => PumpDevice('tor-61b550')
  ..zapStatus = ZapStatus.fromJson(_fx('zap_status'))
  ..zapConfig = ZapConfig.fromJson(_fx('zap_config'))
  ..pins = PinMap.fromJson(_fx('pins_zap'));

Future<void> _pump(WidgetTester t, double width, Widget w) async {
  t.view.physicalSize = Size(width * 2, 4000 * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
  await t.pumpWidget(
    MaterialApp(
      home: Scaffold(body: SingleChildScrollView(child: w)),
    ),
  );
}

void main() {
  test('sim values and feed-in parse', () {
    final c = ZapConfig.fromJson(_fx('zap_config')).inverter;
    expect(c.mode, 'sim');
    expect(c.sim['pv_w'], 2500);
    expect(c.sim['out_w'], isNull); // automatic
    expect(c.feedGrid, isTrue);
    final d = ZapStatus.fromJson(_fx('zap_status')).inverter!.data!;
    expect(d.pvW, 2500);
    expect(d.batV, lessThanOrEqualTo(54));
    expect(['import', 'export', 'none'], contains(d.gridFlow));
  });

  for (final width in [390.0, 1200.0]) {
    testWidgets('inverter cards render at ${width.toInt()}px', (t) async {
      final d = _zap();
      await _pump(
        t,
        width,
        Column(
          children: [
            InverterCard(device: d),
            InverterSettingsCard(device: d, run: (job, [done]) => job()),
          ],
        ),
      );
      expect(t.takeException(), isNull);
      for (final s in [
        'Солнечные панели',
        'Внешняя сеть',
        'Батареи',
        'Выход (нагрузка)',
        'Частота выхода',
        'Значения симулятора',
        'TX контроллера',
      ]) {
        expect(find.text(s), findsWidgets, reason: s);
      }
      expect(find.text('2500 Вт'), findsWidgets);
    });
  }
}
