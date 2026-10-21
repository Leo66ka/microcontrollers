import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/link/serial_link.dart';
import 'package:tears_of_rapture/src/programs/library.dart';
import 'package:tears_of_rapture/src/programs/toolchain.dart';
import 'package:tears_of_rapture/src/registry.dart';
import 'package:tears_of_rapture/src/ui/home_page.dart';

void main() {
  for (final size in [const Size(1400, 900), const Size(390, 844)]) {
    testWidgets(
      'blank board shows up with a flash button at ${size.width.toInt()}px',
      (tester) async {
        tester.view.physicalSize = size;
        tester.view.devicePixelRatio = 1;
        final reg = DeviceRegistry()
          ..newBoards = [
            SerialPortInfo(
              '/dev/cu.usbmodem01',
              espressifVid,
              espRomPid,
              'ESP32_S2',
            ),
          ];
        final lib = ProgramLibrary(Toolchain());
        await tester.pumpWidget(
          MaterialApp(
            home: HomePage(registry: reg, library: lib),
          ),
        );
        await tester.pump();

        expect(find.text('Новая плата'), findsOneWidget);
        expect(
          find.textContaining('пустая или в режиме прошивки'),
          findsOneWidget,
        );

        expect(find.text('Стереть и записать…'), findsOneWidget);
        expect(find.text('Стереть всё'), findsOneWidget);

        // erase asks for a confirmation first; cancel it
        await tester.tap(find.text('Стереть всё'));
        await tester.pump(const Duration(milliseconds: 400));
        expect(find.text('Стереть плату?'), findsOneWidget);
        await tester.tap(find.text('Отмена'));
        await tester.pump(const Duration(milliseconds: 400));
        expect(find.text('Стереть плату?'), findsNothing);

        await tester.tap(find.text('Прошить программу…'));
        await tester.pump(const Duration(milliseconds: 400));
        expect(find.text('В библиотеке нет программ'), findsOneWidget);
        await tester.tap(find.text('Понятно'));
        await tester.pump(const Duration(milliseconds: 400));

        await tester.pumpWidget(const SizedBox());
        reg.dispose();
        tester.view.reset();
      },
    );
  }
}
