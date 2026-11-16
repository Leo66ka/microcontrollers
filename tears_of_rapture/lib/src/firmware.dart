/// Reading a controller firmware file (.bin from `idf.py build`) before sending it.
library;

import 'dart:convert';
import 'dart:typed_data';

/// Build target -> ESP-IDF chip: "esp32s3_n16r8" -> "esp32s3", "esp32c3" -> "esp32c3".
/// A target with a suffix is a board variant of that chip, built with the extra
/// options of `sdkconfig.defaults.<suffix>` (e.g. octal PSRAM of the S3 N16R8).
String idfChip(String target) => target.split('_').first;

/// The variant suffix of a build target ("esp32s3_n16r8" -> "n16r8"), null if none.
String? targetVariant(String target) {
  final i = target.indexOf('_');
  return i < 0 ? null : target.substring(i + 1);
}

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
    this.chip,
  );

  final Uint8List bytes;
  final String fileName;
  final String version;
  final String project;
  final String date;
  final String time;
  final String idf;

  /// ESP-IDF target the image was built for: esp32s2, esp32s3, ...
  final String chip;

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
    // chip id in the image header (esptool numbering)
    const chips = {
      0: 'esp32',
      2: 'esp32s2',
      5: 'esp32c3',
      9: 'esp32s3',
      12: 'esp32c2',
      13: 'esp32c6',
      16: 'esp32h2',
    };
    final chip = chips[bd.getUint16(12, Endian.little)];
    const supported = {'esp32', 'esp32s2', 'esp32s3', 'esp32c3', 'esp32c6'};
    if (!supported.contains(chip)) {
      throw FormatException(
        'прошивка для ${chip ?? 'неизвестного чипа'}: нужны ESP32, ESP32-S2, S3, C3 или C6',
      );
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
      chip!,
    );
    return img;
  }
}
