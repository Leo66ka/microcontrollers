/// "My presets": board presets saved in the app's own data on this device
/// (Application Support / app files), one JSON file each.
library;

import 'dart:convert';
import 'dart:io';

import 'package:path_provider/path_provider.dart';

class SavedPreset {
  SavedPreset(this.name, this.file, this.modified);
  final String name;
  final File file;
  final DateTime modified;
}

class PresetStore {
  static Future<Directory> _dir() async {
    final base = await getApplicationSupportDirectory();
    final d = Directory('${base.path}/presets');
    if (!d.existsSync()) d.createSync(recursive: true);
    return d;
  }

  static String _fileName(String name) {
    final safe = name.trim().replaceAll(RegExp(r'[\\/:*?"<>|\n\r\t]'), '_');
    return '${safe.isEmpty ? 'preset' : safe}.json';
  }

  static Future<List<SavedPreset>> list() async {
    final d = await _dir();
    final out = <SavedPreset>[];
    for (final f in d.listSync().whereType<File>()) {
      if (!f.path.endsWith('.json')) continue;
      final name = f.uri.pathSegments.last.replaceAll(RegExp(r'\.json$'), '');
      out.add(SavedPreset(name, f, f.lastModifiedSync()));
    }
    out.sort((a, b) => b.modified.compareTo(a.modified));
    return out;
  }

  /// Saves under [name] (replaces one with the same name).
  static Future<SavedPreset> save(String name, Map<String, dynamic> preset) async {
    final d = await _dir();
    final f = File('${d.path}/${_fileName(name)}');
    await f.writeAsString(
      const JsonEncoder.withIndent('  ').convert({...preset, 'name': name}),
    );
    return SavedPreset(name, f, DateTime.now());
  }

  static Future<Map<String, dynamic>> load(SavedPreset p) async {
    final j = jsonDecode(await p.file.readAsString());
    if (j is! Map) throw const FormatException('это не пресет');
    return j.cast<String, dynamic>();
  }

  static Future<void> delete(SavedPreset p) async {
    if (p.file.existsSync()) await p.file.delete();
  }
}
