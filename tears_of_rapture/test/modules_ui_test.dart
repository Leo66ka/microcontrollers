// Every module type of the firmware's catalog opens in the editor without
// errors or overflow, on a phone and on a wide screen.
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/rapture_models.dart';
import 'package:tears_of_rapture/src/ui/rapture/modules_editor.dart';
import 'package:tears_of_rapture/src/ui/rapture/quick_attach.dart';

void main() {
  final raw = jsonDecode(
    File('../lolin-s2-mini-main/rapture/main/drv_catalog.json').readAsStringSync(),
  ) as List;
  final catalog = [for (final m in raw) ModType.fromJson((m as Map).cast<String, dynamic>())];
  final hw = RaptureHw.fromJson({
    'board': 'lolin_s2_mini',
    'pins': [for (var g = 1; g <= 21; g++) {'gpio': g, 'rtc': true, 'adc': g <= 10 ? 1 : 2}],
    'roles': {
      'in': [for (var g = 1; g <= 21; g++) g],
      'out': [for (var g = 1; g <= 21; g++) g],
    },
    'modules': raw,
  });
  ModContext ctx() => ModContext(
    catalog: catalog,
    hw: hw,
    pins: [
      {'type': 'uart', 'gpio': [17, 18], 'label': 'RS-485', 'mode': 'rs485', 'rts': 16},
      {'type': 'i2c', 'gpio': [11, 12]},
    ],
    signals: [
      {'id': 'temp', 'name': 'Температура', 'kind': 'value'},
      {'id': 'btn', 'name': 'Кнопка', 'kind': 'bool', 'src': {'type': 'pin', 'pin': 5}},
      {'id': 'man', 'name': 'Ручной', 'kind': 'bool', 'src': {'type': 'manual'}},
    ],
    modules: [{'id': 'ch1', 'type': 'channel', 'name': 'Бойлер'}],
    usedGpios: {11: 'Шина I²C', 12: 'Шина I²C', 17: 'RS-485', 18: 'RS-485'},
    boards: [
      (id: 'tor-61b550', name: 'Zap', signals: [(id: 'led', name: 'Светодиод')]),
    ],
    selfId: 'tor-4b59a2',
  );

  test('catalog parses', () {
    expect(catalog.length, greaterThanOrEqualTo(26));
    for (final m in catalog) {
      expect(m.name, isNotEmpty);
      expect(m.desc, isNotEmpty, reason: m.type);
      expect(modGroups.containsKey(m.group), isTrue, reason: m.type);
    }
    expect(attachments.length, greaterThanOrEqualTo(10));
  });

  for (final size in [const Size(390, 844), const Size(1400, 1000)]) {
    testWidgets('every module form at ${size.width.toInt()}px', (tester) async {
      tester.view.physicalSize = size;
      tester.view.devicePixelRatio = 1;
      for (final ty in catalog) {
        final draft = <String, dynamic>{'id': 'x1', 'type': ty.type, 'name': ty.name, 'board': 'tor-61b550'};
        await tester.pumpWidget(
          MaterialApp(
            home: Scaffold(
              body: ModuleDialog(key: ValueKey(ty.type), draft: draft, type: ty, ctx: ctx()),
            ),
          ),
        );
        await tester.pump();
        expect(find.text(ty.name), findsWidgets, reason: ty.type);
        // defaults were filled in from the catalog
        for (final p in ty.params) {
          if (p.def != null) expect(getKey(draft, p.key), isNotNull, reason: '${ty.type}.${p.key}');
        }
      }
      await tester.pumpWidget(const SizedBox());
      tester.view.reset();
    });
  }
}
