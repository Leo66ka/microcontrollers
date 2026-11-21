/// Flashing a compiled program onto a controller over USB (new or any board).
library;

import 'dart:async';
import 'dart:io';

import 'package:flutter_libserialport/flutter_libserialport.dart';

import '../link/serial_link.dart';
import '../registry.dart';
import '../firmware.dart';
import 'library.dart';
import 'toolchain.dart';

/// Progress of a USB flash, for the UI.
class FlashProgress {
  String stage = 'Подготовка';
  double? value; // 0..1, null = indeterminate
  bool needButtons = false; // ask the user to hold 0 (BOOT) and tap RST
}

class UsbFlasher {
  UsbFlasher(this.toolchain, this.registry);

  final Toolchain toolchain;
  final DeviceRegistry registry;

  /// Off the UI thread: a frozen S2 can block the port list for minutes.
  /// While the list hangs on a frozen board it counts as empty (RST ends that).
  Future<List<SerialPortInfo>> _ports() async =>
      (await listSerialPortsAsync().timeout(
        const Duration(seconds: 3),
        onTimeout: () => const [],
      )).where((p) => p.isEspressif).toList();

  Future<SerialPortInfo?> _waitFor(
    bool Function(SerialPortInfo) pred,
    Duration timeout,
  ) async {
    final end = DateTime.now().add(timeout);
    while (DateTime.now().isBefore(end)) {
      final p = (await _ports()).where(pred).firstOrNull;
      if (p != null) return p;
      await Future.delayed(const Duration(milliseconds: 300));
    }
    return null;
  }

  /// Opening the port at 1200 baud makes our firmware reboot into the ROM bootloader.
  /// On Windows a port has one owner at a time, and the app's own link lets it
  /// go a moment after pauseUsb(): keep trying for a few seconds.
  Future<void> _touch1200(String path, void Function(String) onLine) async {
    final sp = SerialPort(path);
    try {
      var opened = false;
      for (var i = 0; i < 20 && !opened; i++) {
        opened = sp.openReadWrite();
        if (!opened) await Future.delayed(const Duration(milliseconds: 150));
      }
      if (!opened) {
        onLine('  порт $path занят: ${SerialPort.lastError?.message ?? '?'}');
        return;
      }
      sp.config =
          SerialPortConfig() // owned by the port, freed in dispose()
            ..baudRate = 1200
            ..bits = 8
            ..parity = SerialPortParity.none
            ..stopBits = 1;
      await Future.delayed(const Duration(milliseconds: 200));
      sp.close();
    } catch (_) {
      // the board may disconnect while we close: that is the point
    } finally {
      sp.dispose();
    }
  }

  /// esptool's reset before talking to [rom]: the S3 USB-Serial-JTAG resets the chip
  /// into the bootloader itself; the S2 ROM port is already there (no reset).
  static String _before(SerialPortInfo rom) =>
      rom.isUsbJtag ? 'default_reset' : 'no_reset';

  /// PSRAM inside the chip seen by the last [detectChip] (MB, 0 = none or not said).
  int lastPsramMb = 0;

  /// Flash size seen by the last [detectChip] (MB, 0 = not said).
  int lastFlashMb = 0;

  /// Build target for a board: an S3 with 8 MB or more of PSRAM inside (octal)
  /// and 16 MB of flash (N16R8 modules) gets the "esp32s3_n16r8" build when the
  /// program has one (sdkconfig.defaults.n16r8: 16 MB flash layout). Other S3
  /// boards (N8R8 too) get the plain S3 build: it runs there without PSRAM.
  String boardTarget(String chip, Program program) =>
      chip == 'esp32s3' &&
          lastPsramMb >= 8 &&
          lastFlashMb >= 16 &&
          File('${program.src.path}/sdkconfig.defaults.n16r8').existsSync()
      ? 'esp32s3_n16r8'
      : chip;

  /// Asks the chip what it is: "esp32s2", "esp32s3", ... (null if it does not say).
  /// The ROM loader is used (no stub) and stays in download mode afterwards.
  Future<String?> detectChip(
    SerialPortInfo rom,
    void Function(String) onLine,
  ) async {
    String? chip;
    lastPsramMb = 0;
    lastFlashMb = 0;
    final re = RegExp(
      r'(?:Chip is|Detecting chip type\.\.\.)\s*(ESP32(?:-[A-Z0-9]+)?)',
    );
    final psram = RegExp(r'Embedded PSRAM (\d+) ?MB');
    final flash = RegExp(r'Detected flash size: (\d+) ?MB');
    await toolchain.run(
      [
        'python',
        '-m',
        'esptool',
        '-p',
        rom.path,
        '--before',
        _before(rom),
        '--after',
        'no_reset',
        '--no-stub',
        'flash_id', // chip, PSRAM, MAC and the flash size
      ],
      cwd: Directory.systemTemp.path,
      needsIdf: false,
      onLine: (l) {
        final ps = psram.firstMatch(l);
        if (ps != null) lastPsramMb = int.parse(ps.group(1)!);
        final fl = flash.firstMatch(l);
        if (fl != null) lastFlashMb = int.parse(fl.group(1)!);
        final m = re.firstMatch(l);
        if (m == null) return;
        // "ESP32-S2FNR2" (chip name with package) -> target "esp32s2"
        final t = m.group(1)!.toLowerCase().replaceAll('-', '');
        chip ??= RegExp(r'^esp32(?:[a-z]\d+)?').firstMatch(t)?.group(0);
      },
    );
    if (chip != null) onLine('Чип на плате: ${chip!.toUpperCase()}');
    return chip;
  }

  /// Puts the board on [portPath] into ROM download mode: 1200-baud touch for our
  /// firmware, otherwise asks for the buttons. Returns the ROM port or null.
  Future<SerialPortInfo?> _enterDownloadMode(
    String portPath,
    void Function(String) onLine,
    void Function(String s, {double? value, bool buttons}) stage,
  ) async {
    var rom = (await _ports()).where((p) => p.isBootloader).firstOrNull;
    if (rom == null) {
      stage('Перевод платы в режим прошивки');
      onLine('> перезагрузка платы в режим прошивки (1200 бод) на $portPath');
      await _touch1200(portPath, onLine);
      rom = await _waitFor((p) => p.isBootloader, const Duration(seconds: 8));
    }
    if (rom == null) {
      stage('Нажмите кнопки на плате', buttons: true);
      onLine(
        'Плата не перешла в режим прошивки сама (новая плата или другая прошивка).',
      );
      onLine(
        'Зажмите кнопку 0 (BOOT), нажмите и отпустите RST, отпустите 0. Жду до 90 с…',
      );
      rom = await _waitFor((p) => p.isBootloader, const Duration(seconds: 90));
    }
    if (rom == null) onLine('✗ Плата не появилась в режиме прошивки.');
    return rom;
  }

  /// Erases the whole flash (program, settings, Wi-Fi). The board then stays in
  /// download mode and shows up as a new board.
  Future<bool> erase({
    required String portPath,
    required void Function(String) onLine,
    required void Function(FlashProgress) onProgress,
  }) async {
    final pr = FlashProgress();
    void stage(String s, {double? value, bool buttons = false}) {
      pr
        ..stage = s
        ..value = value
        ..needButtons = buttons;
      onProgress(pr);
    }

    await registry.pauseUsb();
    try {
      final rom = await _enterDownloadMode(portPath, onLine, stage);
      if (rom == null) return false;
      onLine('Режим прошивки: ${rom.path}');
      await Future.delayed(const Duration(milliseconds: 500));
      stage('Стирание всей памяти (до минуты)');
      final code = await toolchain.run(
        [
          'python',
          '-m',
          'esptool',
          '--chip',
          'auto',
          '-p',
          rom.path,
          '--before',
          _before(rom),
          '--after',
          'no_reset',
          'erase_flash',
        ],
        cwd: Directory.systemTemp.path,
        needsIdf: false,
        onLine: onLine,
      );
      if (code != 0) {
        onLine('✗ esptool завершился с кодом $code');
        return false;
      }
      onLine(
        '✓ Память стёрта. Плата осталась в режиме прошивки: её можно прошить из библиотеки.',
      );
      return true;
    } finally {
      registry.resumeUsb();
    }
  }

  /// Reads the whole flash of the board on [portPath] (program, settings, Wi-Fi,
  /// name) into [outPath]. Restore: `esptool write_flash 0 <file>` onto a board
  /// with the same chip and flash size. The board restarts its program afterwards.
  Future<bool> backup({
    required String portPath,
    required String outPath,
    required void Function(String) onLine,
    required void Function(FlashProgress) onProgress,
  }) async {
    final pr = FlashProgress();
    void stage(String s, {double? value, bool buttons = false}) {
      pr
        ..stage = s
        ..value = value
        ..needButtons = buttons;
      onProgress(pr);
    }

    // esptool writes to a plain temp path (cmd and non-ASCII folder names do
    // not mix on Windows); the file is moved to the chosen place at the end.
    final tmp = File(
      '${Directory.systemTemp.path}${Platform.pathSeparator}'
      'tor_backup_${DateTime.now().millisecondsSinceEpoch}.bin',
    );
    await registry.pauseUsb();
    try {
      // Not `esptool read_flash`: it keeps 64 blocks in flight and the S2's
      // USB-OTG ROM port stalls on that (Windows: "Write timeout"). The script
      // reads one 4 KB block per ack; if the port freezes anyway (it does now
      // and then), RST revives the board and the next run goes on from there.
      final script = File(
        '${Directory.systemTemp.path}${Platform.pathSeparator}tor_read_flash.py',
      );
      await script.writeAsString(_readFlashScript);
      final re = RegExp(r'^Read (\d+) %');
      const chunk = 0x10000;
      var path = portPath, lastPct = -1, done = false;
      for (var attempt = 1; !done; attempt++) {
        final rom = await _enterDownloadMode(path, onLine, stage);
        if (rom == null) return false;
        onLine('Режим прошивки: ${rom.path}');
        await Future.delayed(const Duration(milliseconds: 500));
        final start = tmp.existsSync() ? tmp.lengthSync() ~/ chunk * chunk : 0;
        if (start > 0) onLine('Продолжаю с ${start ~/ 1024} КБ');
        stage(
          'Чтение памяти (1–2 минуты)',
          value: lastPct < 0 ? 0 : lastPct / 100,
        );
        var failed = false;
        await toolchain.run(
          [
            'python',
            '-I',
            script.path,
            rom.path,
            tmp.path,
            _before(rom).replaceAll('_', '-'),
            '$start',
          ],
          cwd: Directory.systemTemp.path,
          needsIdf: false,
          // a frozen port can keep python from exiting: stop at its last word
          until: (l) => l == 'DONE' || l.startsWith('FAIL'),
          idle: const Duration(seconds: 20),
          onLine: (l) {
            final m = re.firstMatch(l);
            if (m != null) {
              final pct = int.parse(m.group(1)!);
              stage('Чтение памяти (1–2 минуты)', value: pct / 100);
              if (pct ~/ 10 != lastPct ~/ 10) onLine('  $pct %');
              lastPct = pct;
              return; // one line per 64 KB: too chatty for the log
            }
            if (l.startsWith('OK ')) done = true;
            if (l.startsWith('FAIL')) failed = true;
            if (l.startsWith('(нет вывода')) failed = true;
            onLine(l);
          },
        );
        if (done) break;
        if (attempt >= 6) {
          onLine('✗ Чтение не удалось и после $attempt попыток.');
          return false;
        }
        onLine(
          failed
              ? 'Связь с платой по USB зависла (у ESP32-S2 так бывает).'
              : 'Чтение оборвалось.',
        );
        onLine(
          'Нажмите и отпустите RST на плате (кнопку 0 не трогайте) — продолжу с того же места.',
        );
        stage('Нажмите RST на плате');
        final app = await _waitFor(
          (p) => !p.isBootloader,
          const Duration(seconds: 120),
        );
        if (app == null) {
          onLine('✗ Плата не появилась за 2 минуты. Сохранение отменено.');
          return false;
        }
        path = app.path;
        await Future.delayed(
          const Duration(seconds: 2),
        ); // the program starts its USB
      }
      stage('Сохранение файла');
      final out = File(outPath);
      await out.parent.create(recursive: true);
      await tmp.copy(out.path);
      onLine('✓ Сохранено ${tmp.lengthSync() ~/ 1024} КБ: ${out.path}');
      onLine('Вернуть: кнопка «Восстановить из файла (USB)…».');
      stage('Ожидание платы');
      final app = await _waitFor(
        (p) => !p.isBootloader,
        const Duration(seconds: 15),
      );
      onLine(
        app != null
            ? '✓ Программа снова работает, плата на ${app.path}'
            // the S2 restarts its program (Wi-Fi works), but on Windows its USB
            // often stays stuck on the loader's port until RST or a replug
            : 'Программа на плате перезапущена. Если связь по USB не вернулась, нажмите RST на плате.',
      );
      return true;
    } finally {
      if (tmp.existsSync()) {
        try {
          tmp.deleteSync();
        } catch (_) {}
      }
      registry.resumeUsb();
    }
  }

  /// Chip a whole-flash image was read from, by its bootloader header: at 0x0
  /// (S3, C3, C6) or 0x1000 (ESP32, S2). null = not a flash image.
  static String? imageChip(File f) {
    const chips = {
      0: 'esp32',
      2: 'esp32s2',
      5: 'esp32c3',
      9: 'esp32s3',
      12: 'esp32c2',
      13: 'esp32c6',
      16: 'esp32h2',
    };
    final RandomAccessFile r;
    try {
      r = f.openSync();
    } catch (_) {
      return null;
    }
    try {
      final head = r.readSync(0x1000 + 16);
      for (final off in const [0, 0x1000]) {
        if (head.length >= off + 16 && head[off] == 0xE9) {
          final id = head[off + 12] | head[off + 13] << 8;
          final chip = chips[id];
          // the S2 / ESP32 bootloader sits at 0x1000, the others at 0
          final atRight =
              (off == 0x1000) == (chip == 'esp32' || chip == 'esp32s2');
          if (chip != null && atRight) return chip;
        }
      }
      return null;
    } finally {
      r.closeSync();
    }
  }

  /// Writes a whole-flash image made by [backup] back onto the board on
  /// [portPath]: program, settings, Wi-Fi, name, all as they were saved.
  Future<bool> restore({
    required String portPath,
    required String inPath,
    required void Function(String) onLine,
    required void Function(FlashProgress) onProgress,
  }) async {
    final pr = FlashProgress();
    void stage(String s, {double? value, bool buttons = false}) {
      pr
        ..stage = s
        ..value = value
        ..needButtons = buttons;
      onProgress(pr);
    }

    final src = File(inPath);
    final want = imageChip(src);
    if (want == null) {
      onLine(
        '✗ Это не образ памяти контроллера (нет загрузчика в начале файла).',
      );
      return false;
    }
    onLine('Образ: ${want.toUpperCase()}, ${src.lengthSync() ~/ 1024} КБ');
    // a plain temp path for esptool (see backup)
    final tmp = File(
      '${Directory.systemTemp.path}${Platform.pathSeparator}'
      'tor_restore_${DateTime.now().millisecondsSinceEpoch}.bin',
    );
    await src.copy(tmp.path);
    await registry.pauseUsb();
    try {
      final rom = await _enterDownloadMode(portPath, onLine, stage);
      if (rom == null) return false;
      onLine('Режим прошивки: ${rom.path}');
      await Future.delayed(const Duration(milliseconds: 500));
      stage('Определение чипа');
      final String chip;
      if (rom.isUsbJtag) {
        final c = await detectChip(rom, onLine);
        if (c == null) {
          onLine('✗ Не удалось узнать чип на плате.');
          return false;
        }
        chip = c;
      } else {
        chip = 'esp32s2'; // the S2 ROM is known by its USB id (see flash)
        onLine('Чип на плате: ESP32S2 (по USB)');
      }
      if (chip != want) {
        onLine(
          '✗ Образ снят с ${want.toUpperCase()}, а на плате ${chip.toUpperCase()}: '
          'записывать нельзя. Нажмите RST, чтобы плата вернулась к своей программе.',
        );
        return false;
      }
      stage('Запись', value: 0);
      var verified = false, leaving = false;
      final re = RegExp(r'\((\d+) ?%\)');
      final code = await toolchain.run(
        [
          'python',
          '-m',
          'esptool',
          '--chip',
          chip,
          '-p',
          rom.path,
          '-b',
          '460800',
          '--before',
          _before(rom),
          '--after',
          chip == 'esp32s3' ? 'watchdog_reset' : 'hard_reset',
          'write_flash',
          '0',
          tmp.path,
        ],
        cwd: Directory.systemTemp.path,
        needsIdf: false,
        onLine: (l) {
          if (l.startsWith('Writing at')) {
            final m = re.firstMatch(l);
            if (m != null) {
              stage('Запись', value: int.parse(m.group(1)!) / 100);
            }
            return;
          }
          if (l.startsWith('Hash of data verified')) verified = true;
          if (l.startsWith('Leaving')) leaving = true;
          onLine(l);
        },
      );
      // as in flash(): some S2 boards drop USB on the final reset before
      // esptool closes the port, although everything was written and verified
      if (code != 0 && !(verified && leaving)) {
        onLine('✗ esptool завершился с кодом $code');
        return false;
      }
      onLine('✓ Записано и проверено.');
      stage('Запуск программы');
      final samePort = rom.isUsbJtag && chip != 'esp32s3';
      if (samePort) await Future.delayed(const Duration(milliseconds: 1500));
      final app = await _waitFor(
        (p) => samePort ? p.path == rom.path : !p.isBootloader,
        const Duration(seconds: 25),
      );
      onLine(
        app != null
            ? '✓ Программа запущена, плата на ${app.path}'
            : 'Если плата не появилась, нажмите RST.',
      );
      return true;
    } finally {
      try {
        tmp.deleteSync();
      } catch (_) {}
      registry.resumeUsb();
    }
  }

  /// Writes bootloader + partition table + app of [program] through [portPath].
  /// [erase] wipes the whole flash first (settings and Wi-Fi are lost).
  /// The chip on the board is asked first; [ensureBuilt] builds the program for
  /// that chip when needed (e.g. an ESP32-S3 board and a program set up for S2).
  Future<bool> flash({
    required Program program,
    required String portPath,
    required bool erase,
    required void Function(String) onLine,
    required void Function(FlashProgress) onProgress,
    Future<bool> Function(String target)? ensureBuilt,
  }) async {
    final pr = FlashProgress();
    void stage(String s, {double? value, bool buttons = false}) {
      pr
        ..stage = s
        ..value = value
        ..needButtons = buttons;
      onProgress(pr);
    }

    await registry.pauseUsb(); // the app must not hold the port
    try {
      // 1. ROM download mode
      var rom = await _enterDownloadMode(portPath, onLine, stage);
      if (rom == null) return false;
      onLine('Режим прошивки: ${rom.path}');
      await Future.delayed(const Duration(milliseconds: 500));

      // 2. which chip: the program is built for it (S2 and S3 boards look alike).
      // The S2 ROM (USB-OTG, 303A:0002) is known by its USB id. Asking it with a
      // separate esptool run would not do: the S2 leaves download mode ~2 s after
      // esptool lets the port go, so the write would find no port.
      stage('Определение чипа');
      final String target;
      if (rom.isUsbJtag) {
        final c = await detectChip(rom, onLine);
        target = c == null ? program.target : boardTarget(c, program);
        if (target != c && c != null) {
          onLine(
            'Плата: ${target.toUpperCase()} (флеш $lastFlashMb МБ, PSRAM $lastPsramMb МБ)',
          );
        }
      } else {
        target = 'esp32s2';
        onLine('Чип на плате: ESP32S2 (по USB)');
      }
      if (!program.isBuiltFor(target)) {
        if (ensureBuilt == null) {
          onLine('Программа не собрана для $target: сначала «Собрать».');
          return false;
        }
        stage('Сборка для ${target.toUpperCase()} (несколько минут)');
        onLine('> сборка «${program.name}» для $target');
        if (!await ensureBuilt(target)) return false;
      }
      final build = program.buildFor(target);

      // The board may have left download mode meanwhile (a build takes minutes).
      final now = await _ports();
      if (!now.any((p) => p.path == rom!.path && p.isBootloader)) {
        final app = await _waitFor(
          (p) => !p.isBootloader,
          const Duration(seconds: 5),
        );
        onLine('Плата вышла из режима прошивки: перевожу снова');
        rom = await _enterDownloadMode(app?.path ?? portPath, onLine, stage);
        if (rom == null) return false;
        await Future.delayed(const Duration(milliseconds: 500));
      }
      final romPort = rom;

      // 3. esptool (uses build/flash_args: bootloader, partition table, otadata, app)
      stage(erase ? 'Очистка памяти и запись' : 'Запись', value: 0);
      // flash_args: one "0xOFFSET file" line per image
      final total = File('${build.path}/flash_args')
          .readAsLinesSync()
          .where((l) => l.trim().startsWith('0x'))
          .length
          .clamp(1, 16);
      var done = 0;
      var leaving = false;
      final re = RegExp(r'\((\d+) ?%\)');
      final code = await toolchain.run(
        [
          'python',
          '-m',
          'esptool',
          '--chip',
          idfChip(target),
          '-p',
          romPort.path,
          '-b',
          '460800',
          '--before',
          _before(romPort),
          '--after',
          // a USB-Serial-JTAG chip reset keeps the S3 in download mode: the
          // watchdog reset starts the new program (C3 / C6 restart normally)
          idfChip(target) == 'esp32s3' ? 'watchdog_reset' : 'hard_reset',
          'write_flash',
          if (erase) '--erase-all',
          '@flash_args',
        ],
        cwd: build.path,
        needsIdf: false,
        onLine: (l) {
          final m = re.firstMatch(l);
          if (l.startsWith('Writing at')) {
            if (m != null) {
              final pct = int.parse(m.group(1)!);
              stage(
                'Запись',
                value: ((done + pct / 100) / total).clamp(0.0, 1.0),
              );
            }
            return; // too chatty for the log
          }
          if (l.startsWith('Hash of data verified')) done++;
          if (l.startsWith('Leaving')) leaving = true;
          onLine(l);
        },
      );
      // Some chips (ESP32-S2 rev 1.0) drop USB during the final watchdog reset before
      // esptool closes the port, so it exits with an error although every image was
      // written and verified. Treat that as success.
      final written = done >= total && leaving;
      if (code != 0 && !written) {
        onLine('✗ esptool завершился с кодом $code');
        return false;
      }
      if (code != 0) {
        onLine(
          '(esptool не смог закрыть порт после перезагрузки платы: это нормально, всё записано и проверено)',
        );
      }

      // 4. the new program starts
      stage('Запуск программы');
      // C3 / C6: the program keeps the same USB port (USB-Serial-JTAG)
      final samePort = romPort.isUsbJtag && idfChip(target) != 'esp32s3';
      if (samePort) await Future.delayed(const Duration(milliseconds: 1500));
      final app = await _waitFor(
        (p) => samePort ? p.path == romPort.path : !p.isBootloader,
        const Duration(seconds: 25),
      );
      onLine(
        app != null
            ? '✓ Программа запущена, плата на ${app.path}'
            : '✓ Записано. Если плата не появилась, нажмите RST.',
      );
      return true;
    } finally {
      registry.resumeUsb();
    }
  }
}

/// Whole-flash read for [UsbFlasher.backup] (tested on an ESP32-S2 over
/// USB-OTG on Windows: 4 MB in ~100 s). esptool's own read_flash keeps 64
/// blocks in flight and the S2 ROM port stalls on that; here the stub sends
/// one 4 KB block per ack. Even so the S2 port can freeze now and then: the
/// file grows 64 KB at a time, and a new run continues from START.
/// Prints "Read N %", then "OK" and "DONE"; "FAIL ..." on an error.
/// usage: python -I script PORT OUT.bin BEFORE START
const _readFlashScript = r'''
import hashlib, os, struct, sys, time
from esptool.cmds import detect_chip, detect_flash_size
from esptool.util import flash_size_bytes

port, out, before, start = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
BLOCK, CHUNK = 0x1000, 0x10000

def fail(e):
    print(f"FAIL {e}", flush=True)
    os._exit(3)  # closing a frozen port can hang: leave without it

def read_chunk(esp, off, ln):
    # esptool 4 keeps the opcodes in ESP_CMDS, esptool 5 as ESP_READ_FLASH
    op = esp.ESP_CMDS["READ_FLASH"] if hasattr(esp, "ESP_CMDS") else esp.ESP_READ_FLASH
    esp.check_command("read flash", op,
                      struct.pack("<IIII", off, ln, BLOCK, 1))
    data = b""
    while len(data) < ln:
        esp._port.timeout = 5
        data += esp.read()
        esp.write(struct.pack("<I", len(data)))
    if hashlib.md5(data).digest() != esp.read():
        raise RuntimeError(f"checksum mismatch at {off:#x}")
    return data

try:
    esp = detect_chip(port, 115200, before)
    print(f"Chip: {esp.get_chip_description()}", flush=True)
    esp = esp.run_stub()
    size = flash_size_bytes(detect_flash_size(esp) or "4MB")
    print(f"Flash: {size // 1024} KB", flush=True)
    t = time.time()
    with open(out, "r+b" if start and os.path.exists(out) else "wb") as f:
        f.truncate(start)
        f.seek(start)
        for off in range(start, size, CHUNK):
            f.write(read_chunk(esp, off, min(CHUNK, size - off)))
            f.flush()
            os.fsync(f.fileno())
            print(f"Read {min(off + CHUNK, size) * 100 // size} %", flush=True)
except Exception as e:
    fail(e)
print(f"OK {size} bytes in {time.time() - t:.0f} s", flush=True)
try:
    # the S3 USB-Serial-JTAG stays in download mode after a chip reset
    esp.watchdog_reset() if "S3" in esp.CHIP_NAME else esp.hard_reset()
except Exception as e:
    print(f"reset failed: {e}", flush=True)
print("DONE", flush=True)
os._exit(0)
''';
