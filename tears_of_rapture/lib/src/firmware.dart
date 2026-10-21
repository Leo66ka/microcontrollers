/// Reading a controller firmware file (.bin from `idf.py build`) before sending it.
library;

import 'dart:convert';
import 'dart:typed_data';

/// Project name of the pump controller firmware.
const firmwareProject = 'pump_controller';

class FirmwareImage {
  FirmwareImage._(
    this.bytes,
    this.fileName,
    this.version,
    this.project,
    this.date,
    this.time,
    this.idf,
  );

  final Uint8List bytes;
  final String fileName;
  final String version;
  final String project;
  final String date;
  final String time;
  final String idf;

  int get size => bytes.length;

  /// The pump controller program (other programs need an explicit confirmation).
  bool get isPumpController => project == firmwareProject;
  String get buildStamp => '$date $time';

  /// Parses the ESP-IDF app image header. Throws [FormatException] with a
  /// human-readable reason when the file is not controller firmware.
  static FirmwareImage parse(Uint8List b, String fileName) {
    // image header (24 bytes) + first segment header (8) -> esp_app_desc_t
    const descOff = 32;
    if (b.length < descOff + 176 || b[0] != 0xE9) {
      throw const FormatException(
        'это не файл прошивки ESP32 (нужен .bin из папки build)',
      );
    }
    final bd = ByteData.sublistView(b);
    const chipIdEsp32S2 = 2;
    if (bd.getUint16(12, Endian.little) != chipIdEsp32S2) {
      throw const FormatException('прошивка собрана не для ESP32-S2');
    }
    if (bd.getUint32(descOff, Endian.little) != 0xABCD5432) {
      throw const FormatException(
        'в файле нет описания приложения (это загрузчик или таблица разделов?)',
      );
    }
    String str(int off, int len) {
      final raw = b.sublist(descOff + off, descOff + off + len);
      final end = raw.indexOf(0);
      return latin1.decode(end < 0 ? raw : raw.sublist(0, end));
    }

    final img = FirmwareImage._(
      b,
      fileName,
      str(16, 32),
      str(48, 32),
      str(96, 16),
      str(80, 16),
      str(112, 32),
    );
    return img;
  }
}
