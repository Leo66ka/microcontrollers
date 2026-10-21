/// Wi-Fi networks saved on this Mac: names and (after macOS asks the user) passwords.
library;

import 'dart:async';
import 'dart:io';

class MacWifi {
  static bool get supported => Platform.isMacOS;

  static Future<String> _run(
    String exe,
    List<String> args, {
    Duration timeout = const Duration(seconds: 10),
  }) async {
    final r = await Process.run(exe, args).timeout(timeout);
    if (r.exitCode != 0) {
      throw MacWifiException(
        '${r.stderr}'.trim().isEmpty
            ? 'код ${r.exitCode}'
            : '${r.stderr}'.trim(),
        r.exitCode,
      );
    }
    return '${r.stdout}';
  }

  /// Wi-Fi interface, usually en0.
  static Future<String> device() async {
    final out = await _run('/usr/sbin/networksetup', ['-listallhardwareports']);
    final lines = out.split('\n');
    for (var i = 0; i < lines.length - 1; i++) {
      if (lines[i].contains('Wi-Fi') || lines[i].contains('AirPort')) {
        final m = RegExp(r'Device:\s*(\S+)').firstMatch(lines[i + 1]);
        if (m != null) return m.group(1)!;
      }
    }
    return 'en0';
  }

  /// Networks this Mac remembers (most preferred first).
  static Future<List<String>> savedNetworks() async {
    final out = await _run('/usr/sbin/networksetup', [
      '-listpreferredwirelessnetworks',
      await device(),
    ]);
    return out
        .split('\n')
        .skip(1) // "Preferred networks on en0:"
        .map((l) => l.trim())
        .where((l) => l.isNotEmpty)
        .toList();
  }

  /// Password of a saved network from the macOS keychain. macOS shows its own
  /// dialog (administrator password / Touch ID) before giving it out.
  static Future<String> password(String ssid) async {
    try {
      final out = await _run(
        '/usr/bin/security',
        [
          'find-generic-password',
          '-D',
          'AirPort network password',
          '-a',
          ssid,
          '-w',
        ],
        timeout: const Duration(
          minutes: 2,
        ), // waits for the user in the macOS dialog
      );
      return out.trim();
    } on MacWifiException catch (e) {
      if (e.code == 44) {
        throw MacWifiException(
          'пароль сети «$ssid» не найден в связке ключей этого Mac',
          44,
        );
      }
      if (e.code == 51 || e.code == 128 || e.message.contains('canceled')) {
        throw MacWifiException('доступ к паролю не разрешён', e.code);
      }
      rethrow;
    } on TimeoutException {
      throw MacWifiException('macOS не дождалась подтверждения', -1);
    }
  }
}

class MacWifiException implements Exception {
  MacWifiException(this.message, this.code);
  final String message;
  final int code;
  @override
  String toString() => message;
}
