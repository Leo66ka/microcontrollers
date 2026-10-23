import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/ui/rapture/preset_bar.dart';

void main() {
  for (final w in [320.0, 390.0, 1400.0]) {
    testWidgets('preset bar at ${w.toInt()}px', (tester) async {
      tester.view.physicalSize = Size(w, 800);
      tester.view.devicePixelRatio = 1;
      final d = PumpDevice('tor-4b59a2')
        ..preset = {
          'name': 'Очень длинное название пресета для дачи и полива',
          'pins': [],
          'signals': [],
        };
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(
            body: PresetBar(device: d, run: (job, [m]) async => job()),
          ),
        ),
      );
      await tester.pump();
      expect(find.byIcon(Icons.chevron_left), findsOneWidget);
      expect(find.byIcon(Icons.save), findsOneWidget);
      await tester.pumpWidget(const SizedBox());
      d.dispose();
      tester.view.reset();
    });
  }
}
