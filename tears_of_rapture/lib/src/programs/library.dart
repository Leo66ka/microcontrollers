/// Programs (ESP-IDF projects) stored inside the app: import / export / compile.
///
/// On disk: `<app support>/programs/<id>/`
///   program.json   name, description, origin folder, last build
///   src/           the ESP-IDF project (CMakeLists.txt, main/, sdkconfig.defaults, …)
///   build/         build output (not exported)
library;

import 'dart:convert';
import 'dart:io';

import 'package:archive/archive.dart';
import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';

import '../firmware.dart';
import 'toolchain.dart';

/// Not copied into the library / not exported: generated or downloaded at build time.
const _skipNames = {
  'build',
  'managed_components',
  'sdkconfig',
  'sdkconfig.old',
  '.DS_Store',
  '.git',
  '.vscode',
};

/// Generated per chip: build_esp32s3/, sdkconfig.esp32s3 (but not sdkconfig.defaults*).
bool _skip(String name) =>
    _skipNames.contains(name) ||
    name.startsWith('build_') ||
    RegExp(r'^sdkconfig\.esp32').hasMatch(name);

class BuildInfo {
  BuildInfo({
    required this.ok,
    required this.at,
    this.version = '',
    this.appSize = 0,
  });

  BuildInfo.fromJson(Map<String, dynamic> j)
    : ok = j['ok'] == true,
      at =
          DateTime.tryParse('${j['at']}') ??
          DateTime.fromMillisecondsSinceEpoch(0),
      version = '${j['version'] ?? ''}',
      appSize = (j['app_size'] as num?)?.toInt() ?? 0;

  final bool ok;
  final DateTime at;
  final String version;
  final int appSize;

  Map<String, dynamic> toJson() => {
    'ok': ok,
    'at': at.toIso8601String(),
    'version': version,
    'app_size': appSize,
  };
}

class Program {
  Program._(this.dir, Map<String, dynamic> j)
    : id = dir.path.split(Platform.pathSeparator).last,
      name = '${j['name'] ?? ''}',
      description = '${j['description'] ?? ''}',
      origin = j['origin'] as String?,
      createdAt = DateTime.tryParse('${j['created']}') ?? DateTime.now(),
      lastBuild = j['last_build'] is Map
          ? BuildInfo.fromJson((j['last_build'] as Map).cast<String, dynamic>())
          : null;

  final Directory dir;
  final String id;
  String name;
  String description;

  /// Folder the program was imported from (to re-sync while developing).
  String? origin;
  final DateTime createdAt;
  BuildInfo? lastBuild;

  Directory get src => Directory('${dir.path}/src');
  Directory get build => Directory('${dir.path}/build');

  /// Build folder for a chip: the default target (from sdkconfig.defaults) builds
  /// into build/, other chips (e.g. esp32s3) into build_TARGET/.
  Directory buildFor(String t) =>
      t == target ? build : Directory('${dir.path}/build_$t');

  /// project(...) name from CMakeLists.txt, e.g. "pump_controller".
  String get project =>
      _match(r'project\(\s*([A-Za-z0-9_\-]+)', 'CMakeLists.txt') ?? '?';

  /// PROJECT_VER from CMakeLists.txt, e.g. "0.7.0".
  String get version =>
      _match(r'set\(PROJECT_VER\s+"([^"]+)"', 'CMakeLists.txt') ?? '?';

  String get target =>
      _match(r'CONFIG_IDF_TARGET="([^"]+)"', 'sdkconfig.defaults') ?? 'esp32';

  String? _match(String re, String file) {
    final f = File('${src.path}/$file');
    if (!f.existsSync()) return null;
    return RegExp(re).firstMatch(f.readAsStringSync())?.group(1);
  }

  /// Source files, relative paths (for display).
  List<String> files() {
    if (!src.existsSync()) return const [];
    final out = <String>[];
    for (final e in src.listSync(recursive: true)) {
      if (e is! File) continue;
      final rel = e.path.substring(src.path.length + 1);
      if (rel.split(Platform.pathSeparator).any(_skip)) continue;
      out.add(rel);
    }
    return out..sort();
  }

  // ------------------------------------------------------------ build output

  Map<String, dynamic>? _flasherArgs([Directory? b]) {
    final f = File('${(b ?? build).path}/flasher_args.json');
    if (!f.existsSync()) return null;
    try {
      return (jsonDecode(f.readAsStringSync()) as Map).cast<String, dynamic>();
    } catch (_) {
      return null;
    }
  }

  bool get isBuilt => lastBuild?.ok == true && appBinary != null;

  /// Built for chip [t] (esp32s2, esp32s3, ...) from the current sources:
  /// a build older than any source file is stale (other chips are not rebuilt
  /// by "Собрать", so their old image must not be flashed).
  bool isBuiltFor(String t) {
    final ok = t == target
        ? isBuilt
        : appBinaryFor(t) != null &&
              File('${buildFor(t).path}/flash_args').existsSync();
    if (!ok) return false;
    final built = appBinaryFor(t)!.lastModifiedSync();
    final newest = sourcesChangedAt();
    return newest == null || !newest.isAfter(built);
  }

  /// Time of the newest source file (build folders and generated files skipped).
  DateTime? sourcesChangedAt() {
    if (!src.existsSync()) return null;
    DateTime? newest;
    void walk(Directory d) {
      for (final e in d.listSync(followLinks: false)) {
        final name = e.uri.pathSegments.where((x) => x.isNotEmpty).last;
        if (_skip(name) || name == 'dependencies.lock') {
          continue;
        }
        if (e is Directory) {
          walk(e);
        } else if (e is File) {
          final m = e.lastModifiedSync();
          if (newest == null || m.isAfter(newest!)) newest = m;
        }
      }
    }

    walk(src);
    return newest;
  }

  /// The application image (for OTA over Wi-Fi).
  File? get appBinary => appBinaryFor(target);

  File? appBinaryFor(String t) {
    final b = buildFor(t);
    final app = _flasherArgs(b)?['app'];
    final name = app is Map ? app['file'] : null;
    final f = File('${b.path}/${name ?? '$project.bin'}');
    return f.existsSync() ? f : null;
  }

  FirmwareImage? readImage() => readImageFor(target);

  FirmwareImage? readImageFor(String t) {
    final f = appBinaryFor(t);
    if (f == null) return null;
    return FirmwareImage.parse(
      Uint8List.fromList(f.readAsBytesSync()),
      f.path.split(Platform.pathSeparator).last,
    );
  }

  Map<String, dynamic> toJson() => {
    'name': name,
    'description': description,
    'origin': origin,
    'created': createdAt.toIso8601String(),
    if (lastBuild != null) 'last_build': lastBuild!.toJson(),
  };

  void save() => File('${dir.path}/program.json')
      .writeAsStringSync(const JsonEncoder.withIndent('  ').convert(toJson()));
}

class ProgramLibrary extends ChangeNotifier {
  ProgramLibrary(this.toolchain);

  final Toolchain toolchain;
  late Directory root;
  final programs = <Program>[];

  /// Program id -> what is running on it right now ("Сборка…", "Прошивка…").
  final busy = <String, String>{};

  /// App data folder. On desktop computed directly (no plugin: path_provider needs a
  /// native library that only a full rebuild brings in, a hot restart crashed here).
  static Future<Directory> _appDataDir() async {
    final env = Platform.environment;
    const id = 'com.tearsofrapture.tearsOfRapture';
    if (Platform.isMacOS) {
      return Directory('${env['HOME']}/Library/Application Support/$id');
    }
    if (Platform.isLinux) {
      return Directory(
        '${env['XDG_DATA_HOME'] ?? '${env['HOME']}/.local/share'}/$id',
      );
    }
    if (Platform.isWindows) {
      return Directory('${env['APPDATA']}\\TearsOfRapture');
    }
    return getApplicationSupportDirectory(); // phones
  }

  Future<void> load() async {
    final base = await _appDataDir();
    root = Directory('${base.path}/programs')..createSync(recursive: true);
    programs.clear();
    for (final d in root.listSync().whereType<Directory>()) {
      final meta = File('${d.path}/program.json');
      if (!meta.existsSync()) continue;
      try {
        programs.add(
          Program._(
            d,
            (jsonDecode(meta.readAsStringSync()) as Map)
                .cast<String, dynamic>(),
          ),
        );
      } catch (_) {}
    }
    programs.sort((a, b) => a.name.compareTo(b.name));
    notifyListeners();
  }

  Directory _newDir(String name) {
    final slug = name
        .toLowerCase()
        .replaceAll(RegExp(r'[^a-z0-9]+'), '_')
        .replaceAll(RegExp(r'^_|_$'), '');
    var dir = Directory('${root.path}/${slug.isEmpty ? 'program' : slug}');
    for (var i = 2; dir.existsSync(); i++) {
      dir = Directory('${root.path}/${slug}_$i');
    }
    return dir..createSync(recursive: true);
  }

  static void _checkProject(Directory src) {
    if (!File('${src.path}/CMakeLists.txt').existsSync() ||
        !Directory('${src.path}/main').existsSync()) {
      throw const FormatException(
        'это не проект ESP-IDF: нет CMakeLists.txt или папки main',
      );
    }
  }

  static void _copyTree(Directory from, Directory to) {
    to.createSync(recursive: true);
    for (final e in from.listSync(followLinks: false)) {
      final name = e.path.split(Platform.pathSeparator).last;
      if (_skip(name)) continue;
      if (e is Directory) {
        _copyTree(e, Directory('${to.path}/$name'));
      } else if (e is File) {
        e.copySync('${to.path}/$name');
      }
    }
  }

  /// Adds a project folder (e.g. "lolin s2 mini/pump_controller") to the library.
  Future<Program> importFolder(String path, {String? name}) async {
    final from = Directory(path);
    _checkProject(from);
    final display = name ?? path.split(Platform.pathSeparator).last;
    final dir = _newDir(display);
    _copyTree(from, Directory('${dir.path}/src'));
    final p = Program._(dir, {
      'name': display,
      'origin': path,
      'created': DateTime.now().toIso8601String(),
    });
    p.save();
    programs.add(p);
    notifyListeners();
    return p;
  }

  /// Re-copies the sources from the folder the program was imported from.
  Future<void> syncFromOrigin(Program p) async {
    final o = p.origin;
    if (o == null || !Directory(o).existsSync()) {
      throw const FormatException('папка-источник не найдена');
    }
    _checkProject(Directory(o));
    p.src.deleteSync(recursive: true);
    _copyTree(Directory(o), p.src);
    for (final d in p.dir.listSync().whereType<Directory>()) {
      if (d.path.split(Platform.pathSeparator).last.startsWith('build_')) {
        d.deleteSync(recursive: true); // builds for other chips are stale now
      }
    }
    p.lastBuild = null;
    p.save();
    notifyListeners();
  }

  /// Imports a .zip: our export (program.json + src/) or a plain ESP-IDF project.
  Future<Program> importZip(String zipPath) async {
    final archive = ZipDecoder().decodeBytes(File(zipPath).readAsBytesSync());
    final names = [
      for (final f in archive)
        if (f.isFile) f.name,
    ];
    Map<String, dynamic> meta = {};
    String prefix; // path inside the zip that maps to src/
    final metaFile = archive.findFile('program.json');
    if (metaFile != null) {
      meta = (jsonDecode(utf8.decode(metaFile.readBytes()!)) as Map)
          .cast<String, dynamic>();
      prefix = 'src/';
    } else {
      // plain project: CMakeLists.txt at the root or inside one top folder
      final cm =
          names
              .where(
                (n) => n.endsWith('CMakeLists.txt') && n.split('/').length <= 2,
              )
              .toList()
            ..sort((a, b) => a.length.compareTo(b.length));
      if (cm.isEmpty) {
        throw const FormatException(
          'в архиве нет проекта ESP-IDF (CMakeLists.txt)',
        );
      }
      prefix = cm.first.substring(0, cm.first.length - 'CMakeLists.txt'.length);
    }
    final display =
        '${meta['name'] ?? zipPath.split(Platform.pathSeparator).last.replaceAll('.zip', '')}';
    final dir = _newDir(display);
    final src = Directory('${dir.path}/src');
    for (final f in archive) {
      if (!f.isFile || !f.name.startsWith(prefix)) continue;
      final rel = f.name.substring(prefix.length);
      if (rel.isEmpty || rel.split('/').any((s) => s == '..' || _skip(s))) {
        continue;
      }
      final out = File('${src.path}/$rel');
      out.parent.createSync(recursive: true);
      out.writeAsBytesSync(f.readBytes()!);
    }
    try {
      _checkProject(src);
    } catch (_) {
      dir.deleteSync(recursive: true);
      rethrow;
    }
    final p = Program._(dir, {
      'name': display,
      'description': meta['description'] ?? '',
      'created': DateTime.now().toIso8601String(),
    });
    p.save();
    programs.add(p);
    notifyListeners();
    return p;
  }

  /// Writes program.json + src/ into a .zip.
  Future<void> exportZip(Program p, String zipPath) async {
    final archive = Archive();
    final meta = {
      'name': p.name,
      'description': p.description,
      'project': p.project,
      'version': p.version,
    };
    archive.addFile(
      ArchiveFile.bytes(
        'program.json',
        utf8.encode(const JsonEncoder.withIndent('  ').convert(meta)),
      ),
    );
    for (final rel in p.files()) {
      final bytes = File('${p.src.path}/$rel').readAsBytesSync();
      archive.addFile(
        ArchiveFile.bytes(
          'src/${rel.replaceAll(Platform.pathSeparator, '/')}',
          bytes,
        ),
      );
    }
    File(zipPath).writeAsBytesSync(ZipEncoder().encodeBytes(archive));
  }

  Future<void> delete(Program p) async {
    programs.remove(p);
    if (p.dir.existsSync()) p.dir.deleteSync(recursive: true);
    notifyListeners();
  }

  Future<void> rename(Program p, String name, String description) async {
    p
      ..name = name
      ..description = description
      ..save();
    notifyListeners();
  }

  /// ESP-IDF reads sdkconfig.defaults only when the build has no sdkconfig yet.
  /// After the program's defaults changed (e.g. "Обновить из папки"), the old
  /// sdkconfig would silently keep the old options: rebuild from scratch.
  void _dropStaleSdkconfig(
    Program p,
    Directory b,
    void Function(String) onLine,
  ) {
    final cfg = File('${b.path}/sdkconfig');
    if (!cfg.existsSync()) return;
    final built = cfg.lastModifiedSync();
    final changed = p.src
        .listSync()
        .whereType<File>()
        .where((f) => f.uri.pathSegments.last.startsWith('sdkconfig.defaults'))
        .any((f) => f.lastModifiedSync().isAfter(built));
    if (!changed) return;
    // Sub-builds (bootloader, ULP) cache the old options too: start clean.
    onLine('sdkconfig.defaults изменился: сборка начинается с чистой папки');
    b.deleteSync(recursive: true);
  }

  /// Compiles the program with ESP-IDF for chip [target] (default: the one in
  /// sdkconfig.defaults). Output lines go to [onLine].
  Future<bool> build(
    Program p,
    void Function(String) onLine, {
    String? target,
  }) async {
    final t = target ?? p.target;
    final b = p.buildFor(t);
    final variant = targetVariant(t);
    if (variant != null &&
        !File('${p.src.path}/sdkconfig.defaults.$variant').existsSync()) {
      onLine(
        '✗ У программы нет sdkconfig.defaults.$variant: '
        'она не умеет собираться для ${t.toUpperCase()}',
      );
      return false;
    }
    busy[p.id] = 'Сборка ($t)…';
    notifyListeners();
    try {
      _dropStaleSdkconfig(p, b, onLine);
      onLine('> idf.py build  (${p.project} ${p.version}, $t)');
      final code = await toolchain.run(
        [
          'idf.py',
          '-C',
          p.src.path,
          '-B',
          b.path,
          if (t != p.target) ...['-D', 'IDF_TARGET=${idfChip(t)}'],
          // board variant: the program's defaults plus sdkconfig.defaults.<variant>
          // (ESP-IDF adds sdkconfig.defaults.<chip> to each by itself)
          if (variant != null) ...[
            '-D',
            'SDKCONFIG_DEFAULTS=${p.src.path}/sdkconfig.defaults;'
                '${p.src.path}/sdkconfig.defaults.$variant',
          ],
          '-D',
          'SDKCONFIG=${b.path}/sdkconfig',
          'build',
        ],
        cwd: p.dir.path,
        onLine: onLine,
      );
      final bin = p.appBinaryFor(t);
      final ok = code == 0 && bin != null;
      if (t == p.target) {
        // the card shows the default chip's build; other chips just keep their folder
        p.lastBuild = BuildInfo(
          ok: ok,
          at: DateTime.now(),
          version: p.version,
          appSize: ok ? bin.lengthSync() : 0,
        );
        p.save();
      }
      onLine(
        ok
            ? '✓ Сборка успешна: ${bin.path}'
            : '✗ Сборка не удалась (код $code)',
      );
      return ok;
    } finally {
      busy.remove(p.id);
      notifyListeners();
    }
  }
}
