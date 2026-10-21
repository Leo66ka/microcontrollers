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
          'no_reset',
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
  Future<bool> flash({
    required Program program,
    required String portPath,
    required bool erase,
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

    if (!program.isBuilt) {
      onLine('Программа не собрана: сначала «Собрать».');
      return false;
    }
    await registry.pauseUsb(); // the app must not hold the port
    try {
      // 1. ROM download mode
      final rom = await _enterDownloadMode(portPath, onLine, stage);
      if (rom == null) return false;
      onLine('Режим прошивки: ${rom.path}');
      await Future.delayed(const Duration(milliseconds: 500));

      // 2. esptool (uses build/flash_args: bootloader, partition table, otadata, app)
      stage(erase ? 'Очистка памяти и запись' : 'Запись', value: 0);
      // flash_args: one "0xOFFSET file" line per image
      final total = File('${program.build.path}/flash_args')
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
          program.target,
          '-p',
          rom.path,
          '-b',
          '460800',
          '--before',
          'no_reset',
          '--after',
          'hard_reset',
          'write_flash',
          if (erase) '--erase-all',
          '@flash_args',
        ],
        cwd: program.build.path,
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

      // 3. the new program starts
      stage('Запуск программы');
      final app = await _waitFor(
        (p) => !p.isBootloader,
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
