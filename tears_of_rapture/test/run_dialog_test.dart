import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/programs/flasher.dart';
import 'package:tears_of_rapture/src/ui/programs_page.dart';

/// Regression: a job that notifies listeners immediately (like ProgramLibrary.build)
/// used to throw "setState() or markNeedsBuild() called during build".
void main() {
  testWidgets('job notifying listeners at start does not break the build', (
    tester,
  ) async {
    final busy = ValueNotifier<int>(0);
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: ListenableBuilder(
            listenable: busy,
            builder: (context, _) => Column(
              children: [
                Text('busy ${busy.value}'),
                ElevatedButton(
                  onPressed: () => showDialog(
                    context: context,
                    builder: (_) => RunDialog(
                      title: 'test',
                      job: (log, progress) async {
                        busy.value++; // notifies synchronously, like library.build()
                        log('line 1');
                        progress(FlashProgress()..stage = 'stage');
                        await Future.delayed(const Duration(milliseconds: 10));
                        log('✓ done');
                        return true;
                      },
                    ),
                  ),
                  child: const Text('run'),
                ),
              ],
            ),
          ),
        ),
      ),
    );
    await tester.tap(find.text('run'));
    await tester.pump(); // dialog built
    await tester.pump(); // post-frame start
    await tester.pump(const Duration(milliseconds: 50));
    expect(tester.takeException(), isNull);
    expect(find.text('busy 1'), findsOneWidget);
    expect(find.text('✓ done'), findsOneWidget);
  });
}
