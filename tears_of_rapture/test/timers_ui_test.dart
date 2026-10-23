import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/rapture_models.dart';
import 'package:tears_of_rapture/src/ui/rapture/timers_card.dart';

void main() {
  PumpDevice dev({int countdown = 0}) => PumpDevice('tor-4b59a2')
    ..preset = {
      'name': 'Тест',
      'signals': [
        {'id': 'pump', 'name': 'Насос', 'kind': 'bool', 'src': {'type': 'manual'}},
      ],
      'modules': [
        {
          'id': 'tm1',
          'type': 'timers',
          'name': 'Таймеры насоса',
          'target': 'pump',
          'events': [
            {'at': '05:30', 'days': '1234567', 'action': 'on', 'enabled': true},
            {'at': '08:00', 'days': '12345', 'action': 'off', 'enabled': false},
            {'at': '21:15', 'days': '67', 'action': 'toggle', 'enabled': true},
          ],
          'circulate': {'enabled': true, 'from': '08:00', 'to': '20:00', 'on_min': 10, 'off_min': 50},
        },
      ],
    }
    ..rapture = RaptureStatus.fromJson({
      'preset': 'Тест',
      'signals': [],
      'pins': [],
      'modules': [
        {
          'id': 'tm1',
          'type': 'timers',
          'name': 'Таймеры насоса',
          'outs': {'on': true, 'countdown_s': countdown, 'next_event_min': 95, 'clock_ok': true},
          'info': {'countdown_do': 'off'},
        },
      ],
    });

  test('days text', () {
    expect(daysText('1234567'), 'Каждый день');
    expect(daysText('12345'), 'Будни');
    expect(daysText('67'), 'Выходные');
    expect(daysText('135'), 'Пн, Ср, Пт');
  });

  for (final size in [const Size(390, 844), const Size(1400, 1000)]) {
    for (final cd in [0, 3725]) {
      testWidgets('timers card at ${size.width.toInt()}px, countdown $cd', (tester) async {
        tester.view.physicalSize = size;
        tester.view.devicePixelRatio = 1;
        final d = dev(countdown: cd);
        await tester.pumpWidget(
          MaterialApp(
            home: Scaffold(
              body: SingleChildScrollView(
                child: TimersPanel(device: d, run: (job, [msg]) async => job()),
              ),
            ),
          ),
        );
        await tester.pump();
        expect(find.text('05:30'), findsOneWidget);
        expect(find.text('Насос: ВКЛ'), findsOneWidget);
        expect(find.text('Будни'), findsOneWidget);
        Future<void> open(String tab) async {
          await tester.ensureVisible(find.text(tab));
          await tester.pumpAndSettle();
          await tester.tap(find.text(tab));
          await tester.pumpAndSettle();
        }

        for (final tab in ['Отсчёт', 'Цикл', 'Случайно', 'Импульс', 'Расписание']) {
          await open(tab);
        }
        await open('Отсчёт');
        expect(find.text(cd > 0 ? '1:02:05' : 'Запустить'), findsOneWidget);
        await tester.pumpWidget(const SizedBox());
        d.dispose();
        tester.view.reset();
      });
    }
  }
}
