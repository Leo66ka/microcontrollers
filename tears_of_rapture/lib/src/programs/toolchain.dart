/// ESP-IDF on this computer: used to compile programs and flash them over USB.
library;

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

bool get toolchainSupported =>
    Platform.isMacOS || Platform.isLinux || Platform.isWindows;

class Toolchain extends ChangeNotifier {
  /// ESP-IDF folder (contains export.sh / export.bat).
  String idfPath = '';

  /// Extra PATH entries for the build (Python 3.12, cmake, ninja from Homebrew…).
  String extraPath = '';

  /// Result of the last check, e.g. "ESP-IDF v5.5.6"; null = not checked / failed.
  String? version;
  String? checkError;

  String get _home =>
      Platform.environment['HOME'] ?? Platform.environment['USERPROFILE'] ?? '';

  Future<void> load() async {
    final p = await SharedPreferences.getInstance();
    idfPath = p.getString('idf_path') ?? _detectIdf() ?? '';
    extraPath = p.getString('idf_extra_path') ?? _detectExtraPath();
    notifyListeners();
  }

  Future<void> save() async {
    final p = await SharedPreferences.getInstance();
    await p.setString('idf_path', idfPath);
    await p.setString('idf_extra_path', extraPath);
    notifyListeners();
  }

  /// Newest ~/esp/esp-idf* that has an export script.
  String? _detectIdf() {
    final env = Platform.environment['IDF_PATH'];
    if (env != null && Directory(env).existsSync()) return env;
    final esp = Directory('$_home/esp');
    if (!esp.existsSync()) return null;
    final dirs =
        esp
            .listSync()
            .whereType<Directory>()
            .where(
              (d) => d.path
                  .split(Platform.pathSeparator)
                  .last
                  .startsWith('esp-idf'),
            )
            .where(
              (d) =>
                  File('${d.path}/export.sh').existsSync() ||
                  File('${d.path}/export.bat').existsSync(),
            )
            .map((d) => d.path)
            .toList()
          ..sort();
    return dirs.isEmpty ? null : dirs.last;
  }

  String _detectExtraPath() {
    if (Platform.isWindows) return '';
    // GUI apps on macOS start with a minimal PATH; ESP-IDF here needs Python 3.12 and Homebrew tools.
    const candidates = [
      '/opt/homebrew/opt/python@3.12/libexec/bin',
      '/opt/homebrew/bin',
      '/usr/local/bin',
    ];
    return candidates.where((c) => Directory(c).existsSync()).join(':');
  }

  /// Runs [cmd] with the ESP-IDF environment active. Output lines go to [onLine].
  /// Returns the exit code. [needsIdf] false (esptool alone): without ESP-IDF
  /// the command runs as is, with the system Python (`pip install esptool`).
  Future<int> run(
    List<String> cmd, {
    required String cwd,
    required void Function(String line) onLine,
    bool needsIdf = true,
    bool Function(String line)? until,
    Duration? idle,
  }) async {
    if (idfPath.isEmpty && needsIdf) {
      onLine('ESP-IDF не найден: укажите папку ESP-IDF в настройках программ.');
      return -1;
    }
    final Process p;
    if (idfPath.isEmpty) {
      try {
        p = await Process.start(
          cmd.first,
          cmd.skip(1).toList(),
          workingDirectory: cwd,
          runInShell: Platform.isWindows,
        );
      } on ProcessException catch (e) {
        onLine('✗ не удалось запустить ${cmd.first}: ${e.message}');
        onLine('Нужен Python с esptool (pip install esptool) или ESP-IDF.');
        return -1;
      }
    } else if (Platform.isWindows) {
      final quoted = cmd.map((a) => a.contains(' ') ? '"$a"' : a).join(' ');
      p = await Process.start('cmd', [
        '/c',
        'call "$idfPath\\export.bat" >nul && $quoted',
      ], workingDirectory: cwd);
    } else {
      // "$@" keeps arguments with spaces intact.
      const script =
          'export PATH="\$TOR_EXTRA_PATH:\$PATH"; '
          '. "\$IDF_PATH/export.sh" >/dev/null 2>&1 || { echo "export.sh failed"; exit 99; }; '
          'exec "\$@"';
      p = await Process.start(
        '/bin/bash',
        ['-c', script, 'bash', ...cmd],
        workingDirectory: cwd,
        environment: {
          'IDF_PATH': idfPath,
          'TOR_EXTRA_PATH': extraPath,
          'HOME': _home,
        },
      );
    }
    // [until]: a line that ends the run at once. [idle]: no output for that
    // long ends it too (code -2). Both are for a process that may hang in the
    // OS on a frozen USB port and never exit: it is killed and left behind.
    final finished = Completer<int>();
    Timer? idleTimer;
    void arm() {
      if (idle == null) return;
      idleTimer?.cancel();
      idleTimer = Timer(idle, () {
        onLine('(нет вывода ${idle.inSeconds} с: процесс остановлен)');
        p.kill();
        if (!finished.isCompleted) finished.complete(-2);
      });
    }

    arm();
    void line(String l) {
      if (finished.isCompleted) return;
      arm();
      onLine(l);
      if (until != null && until(l)) {
        idleTimer?.cancel();
        p.kill();
        finished.complete(0);
      }
    }

    final done = <Future>[];
    for (final stream in [p.stdout, p.stderr]) {
      done.add(
        stream
            .transform(const Utf8Decoder(allowMalformed: true))
            .transform(const LineSplitter())
            .forEach(line),
      );
    }
    unawaited(
      p.exitCode.then((code) async {
        await Future.wait(done);
        idleTimer?.cancel();
        if (!finished.isCompleted) finished.complete(code);
      }),
    );
    return finished.future;
  }

  /// Checks that ESP-IDF works: runs `idf.py --version`.
  Future<bool> check() async {
    final out = <String>[];
    final code = await run(
      ['idf.py', '--version'],
      cwd: _home,
      onLine: out.add,
    );
    final v = out.where((l) => l.contains('ESP-IDF')).firstOrNull;
    if (code == 0 && v != null) {
      version = v.trim();
      checkError = null;
    } else {
      version = null;
      checkError = out.isEmpty ? 'код $code' : out.last;
    }
    notifyListeners();
    return version != null;
  }
}
