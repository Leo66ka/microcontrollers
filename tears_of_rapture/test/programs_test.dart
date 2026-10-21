import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:tears_of_rapture/src/programs/library.dart';
import 'package:tears_of_rapture/src/programs/toolchain.dart';

/// Firmware folder next to the app (renamed over time).
final _fwRoot = ['../lolin s2 mini', '../lolin-s2-mini-main'].firstWhere(
  (d) => Directory(d).existsSync(),
  orElse: () => '../lolin s2 mini',
);
final _project = '$_fwRoot/pump_controller';

void main() {
  late Directory tmp;
  late ProgramLibrary lib;

  setUp(() {
    tmp = Directory.systemTemp.createTempSync('tor_programs_');
    lib = ProgramLibrary(Toolchain())
      ..root = Directory('${tmp.path}/programs')
      ..root.createSync();
  });
  tearDown(() => tmp.deleteSync(recursive: true));

  test(
    'imports a project folder, exports and re-imports it',
    () async {
      final p = await lib.importFolder(_project);
      expect(p.project, 'pump_controller');
      expect(p.version, matches(RegExp(r'^\d+\.\d+\.\d+$')));
      expect(p.target, 'esp32s2');
      final files = p.files();
      expect(files, contains('main/ulp/main.c'));
      expect(files, contains('sdkconfig.defaults'));
      expect(
        files.any(
          (f) => f.startsWith('build') || f.startsWith('managed_components'),
        ),
        isFalse,
      );

      final zip = '${tmp.path}/export.zip';
      await lib.exportZip(p, zip);
      final again = await lib.importZip(zip);
      expect(again.project, p.project);
      expect(again.files(), files);
      expect(lib.programs.length, 2);
      expect(again.dir.path, isNot(p.dir.path));
    },
    skip: Directory(_project).existsSync()
        ? false
        : 'pump_controller not on this computer',
  );

  test('rejects a folder that is not an ESP-IDF project', () async {
    expect(() => lib.importFolder(tmp.path), throwsFormatException);
  });
}
