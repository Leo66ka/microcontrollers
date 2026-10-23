/// Flashing a compiled program onto a controller over USB (new or any board).
library;

import 'dart:async';
import 'dart:io';

import 'package:flutter_libserialport/flutter_libserialport.dart';

import '../link/serial_link.dart';
import '../registry.dart';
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

  List<SerialPortInfo> _ports() =>
      listSerialPorts().where((p) => p.isEspressif).toList();

  Future<SerialPortInfo?> _waitFor(
    bool Function(SerialPortInfo) pred,
    Duration timeout,
  ) async {
    final end = DateTime.now().add(timeout);
    while (DateTime.now().isBefore(end)) {
      final p = _ports().where(pred).firstOrNull;
      if (p != null) return p;
      await Future.delayed(const Duration(milliseconds: 300));
    }
    return null;
  }

  /// Opening the port at 1200 baud makes our firmware reboot into the ROM bootloader.
  Future<void> _touch1200(String path) async {
    final sp = SerialPort(path);
    try {
      if (!sp.openReadWrite()) return;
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

  /// Asks the chip what it is: "esp32s2", "esp32s3", ... (null if it does not say).
  /// The ROM loader is used (no stub) and stays in download mode afterwards.
  Future<String?> detectChip(
    SerialPortInfo rom,
    void Function(String) onLine,
  ) async {
    String? chip;
    final re = RegExp(
      r'(?:Chip is|Detecting chip type\.\.\.)\s*(ESP32(?:-[A-Z0-9]+)?)',
    );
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
        'read_mac',
      ],
      cwd: Directory.systemTemp.path,
      onLine: (l) {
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
    var rom = _ports().where((p) => p.isBootloader).firstOrNull;
    if (rom == null) {
      stage('Перевод платы в режим прошивки');
      onLine('> перезагрузка платы в режим прошивки (1200 бод) на $portPath');
      await _touch1200(portPath);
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
        target = await detectChip(rom, onLine) ?? program.target;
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
      if (!_ports().any((p) => p.path == rom!.path && p.isBootloader)) {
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
          target,
          '-p',
          romPort.path,
          '-b',
          '460800',
          '--before',
          _before(romPort),
          '--after',
          // a USB-Serial-JTAG chip reset keeps the S3 in download mode: the
          // watchdog reset starts the new program (C3 / C6 restart normally)
          target == 'esp32s3' ? 'watchdog_reset' : 'hard_reset',
          'write_flash',
          if (erase) '--erase-all',
          '@flash_args',
        ],
        cwd: build.path,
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
      final samePort = romPort.isUsbJtag && target != 'esp32s3';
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
