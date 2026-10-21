import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/models.dart';
import 'package:tears_of_rapture/src/rapture_models.dart';
import 'package:tears_of_rapture/src/ui/rapture/preset_editor.dart';
import 'package:tears_of_rapture/src/ui/rapture/preset_templates.dart';
import 'package:tears_of_rapture/src/ui/rapture/signals_panel.dart';

// Real replies of the modular firmware (rapture 1.0.0 on a Lolin S3 Mini).
Map<String, dynamic> _fx(String name) =>
    jsonDecode(File('test/fixtures/$name.json').readAsStringSync())
        as Map<String, dynamic>;

PumpDevice _board() => PumpDevice('tor-f17298')
  ..info = DeviceInfo.fromJson(_fx('rap_info'))
  ..rapture = RaptureStatus.fromJson(_fx('rap_status'))
  ..preset = _fx('rap_preset')
  ..hw = RaptureHw.fromJson(_fx('rap_hw'));

Future<void> _pump(WidgetTester t, double width, Widget w) async {
  t.view.physicalSize = Size(width * 2, 3000 * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
  await t.pumpWidget(
    MaterialApp(
      home: Scaffold(body: SingleChildScrollView(child: w)),
    ),
  );
}

void main() {
  test('status, preset, hw and frame parse', () {
    final st = RaptureStatus.fromJson(_fx('rap_status'));
    expect(RaptureStatus.looksLike(_fx('rap_status')), isTrue);
    expect(
      st.signals.map((s) => s.id),
      containsAll(['bat', 'bat_low', 'pump']),
    );
    final bat = st.signals.firstWhere((s) => s.id == 'bat');
    expect(bat.isValue, isTrue);
    expect(bat.valueText, contains('В'));
    final hw = RaptureHw.fromJson(_fx('rap_hw'));
    expect(hw.role('adc'), contains(1));
    expect(hw.role('adc'), isNot(contains(21)));
    expect(hw.effects.map((e) => e.fx), contains('plasma'));
    final f = LedFrame.fromJson(_fx('rap_frame'));
    expect(f.isMatrix, isTrue);
    expect(f.px, hasLength(64));
    expect(f.index(0, 1), 15); // serpentine: row 1 runs backwards
    expect(_board().isRapture, isTrue);
    expect(_board().info!.chipTarget, 'esp32s3');
  });

  test('templates reference only their own pins and signals', () {
    for (final chip in ['esp32s2', 'esp32s3']) {
      for (final e in presetTemplates(chip).entries) {
        final p = e.value;
        final gpios = {
          for (final pin in p['pins'] as List) ...gpiosOf(pin as Map),
        };
        expect(
          gpios.length,
          (p['pins'] as List).fold<int>(
            0,
            (n, x) => n + gpiosOf(x as Map).length,
          ),
          reason: '${e.key}: GPIO used twice',
        );
        final ids = {for (final s in p['signals'] as List) (s as Map)['id']};
        for (final s in p['signals'] as List) {
          for (final b in ((s as Map)['bind'] as List? ?? const [])) {
            expect(
              gpios,
              contains((b as Map)['pin']),
              reason: '${e.key}: ${s['id']}',
            );
          }
          final src = s['src'] as Map;
          if (src['type'] == 'signal') expect(ids, contains(src['signal']));
          if (src['type'] == 'pin') expect(gpios, contains(src['pin']));
        }
      }
    }
  });

  for (final width in [390.0, 1200.0]) {
    testWidgets('modular board cards at ${width.toInt()}px', (t) async {
      final d = _board();
      await _pump(
        t,
        width,
        Column(
          children: [
            SignalsPanel(device: d, run: (job, [done]) => job()),
            PresetEditorCard(device: d, run: (job, [done]) => job()),
          ],
        ),
      );
      expect(t.takeException(), isNull);
      expect(find.text('Батарея'), findsWidgets);
      expect(find.text('Конструктор'), findsOneWidget);

      // pin dialog
      await t.tap(find.text('Затвор MOSFET').first);
      await t.pumpAndSettle();
      expect(find.text('Что подключено'), findsOneWidget);
      expect(t.takeException(), isNull);
      await t.tap(find.text('Отмена'));
      await t.pumpAndSettle();

      // signal dialog with its outputs
      await t.tap(find.text('Насос').last);
      await t.pumpAndSettle();
      expect(find.text('Выходы (все работают вместе)'), findsOneWidget);
      expect(t.takeException(), isNull);
      await t.tap(find.text('Отмена'));
      await t.pumpAndSettle();
    });
  }
}
