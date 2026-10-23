import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/app_services.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/link/http_link.dart';
import 'package:tears_of_rapture/src/models.dart';
import 'package:tears_of_rapture/src/programs/library.dart';
import 'package:tears_of_rapture/src/programs/toolchain.dart';
import 'package:tears_of_rapture/src/ui/device_page.dart';

void main() {
  testWidgets(
    'a Wi-Fi-only controller can get another program and a settings reset',
    (tester) async {
      tester.view.physicalSize = const Size(1400, 1000);
      tester.view.devicePixelRatio = 1;
      AppServices.library = ProgramLibrary(Toolchain());
      final d = PumpDevice('tor-4b59a2')
        ..info = DeviceInfo.fromJson(const {
          'id': 'tor-4b59a2',
          'name': 'Pump Country House',
          'project': 'pump_controller',
          'fw': '0.8.3',
          'wifi': {
            'connected': true,
            'ip': '192.168.0.21',
            'saved': [],
            'max_saved': 5,
          },
        });
      await tester.runAsync(
        () async => d.attachWifi(HttpLink('192.0.2.1')),
      ); // test address, never answers
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(body: DeviceView(device: d)),
        ),
      );
      await tester.pump(const Duration(milliseconds: 100));
      // the section is in the "Контроллер" panel: open it
      await tester.scrollUntilVisible(
        find.widgetWithText(FilterChip, 'Контроллер'),
        300,
        scrollable: find.byType(Scrollable).first,
      );
      await tester.tap(find.widgetWithText(FilterChip, 'Контроллер'));
      await tester.pump(const Duration(milliseconds: 100));
      await tester.scrollUntilVisible(
        find.text('Перепрошивка и сброс'),
        300,
        scrollable: find.byType(Scrollable).first,
      );
      expect(find.text('Записать программу по Wi-Fi…'), findsOneWidget);
      expect(find.text('Сбросить настройки…'), findsOneWidget);
      expect(find.text('Стереть всё (USB)…'), findsNothing);
      await tester.pumpWidget(const SizedBox());
      d.dispose();
      AppServices.library = null;
      tester.view.reset();
    },
  );
}
