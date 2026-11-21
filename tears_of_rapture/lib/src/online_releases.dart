/// rapture releases on the internet: a public GitHub repository with a
/// latest.json at its root, so boards can download their update themselves
/// ("ota_url", also through the cloud).
///
/// latest.json:
///   {"version": "1.0.16", "date": "2026-11-21",
///    "files": {"esp32s2": "1.0.16/rapture-esp32s2-1.0.16-ota.bin", ...},
///    "notes": "..."}
library;

import 'dart:convert';
import 'dart:io';

const releasesBase =
    'https://raw.githubusercontent.com/leovashka/rapture-releases/main';

class OnlineRelease {
  OnlineRelease(this.version, this.date, this.notes, this.files);

  final String version;
  final String date;
  final String notes;
  final Map<String, String> files; // build target -> path in the repository

  /// Download link of the update file for a board's build target, or null.
  String? urlFor(String target) {
    final p = files[target];
    return p == null ? null : '$releasesBase/$p';
  }

  static OnlineRelease? _cached;
  static DateTime? _cachedAt;

  /// The newest release (cached for 10 minutes); throws when it cannot be read.
  static Future<OnlineRelease> latest({bool force = false}) async {
    final c = _cached;
    if (!force &&
        c != null &&
        DateTime.now().difference(_cachedAt!) < const Duration(minutes: 10)) {
      return c;
    }
    final client = HttpClient()
      ..connectionTimeout = const Duration(seconds: 10);
    try {
      final req = await client.getUrl(Uri.parse('$releasesBase/latest.json'));
      final res = await req.close().timeout(const Duration(seconds: 15));
      final body = await res.transform(utf8.decoder).join();
      if (res.statusCode != 200) {
        throw HttpException('список выпусков: HTTP ${res.statusCode}');
      }
      final j = jsonDecode(body) as Map;
      final files = <String, String>{};
      (j['files'] as Map? ?? {}).forEach((k, v) => files['$k'] = '$v');
      final r = OnlineRelease(
        '${j['version'] ?? ''}',
        '${j['date'] ?? ''}',
        '${j['notes'] ?? ''}',
        files,
      );
      _cached = r;
      _cachedAt = DateTime.now();
      return r;
    } finally {
      client.close(force: true);
    }
  }
}

/// -1 / 0 / 1 for versions like "1.0.16".
int compareVersions(String a, String b) {
  List<int> p(String v) =>
      v.split('.').map((x) => int.tryParse(x.trim()) ?? 0).toList();
  final x = p(a), y = p(b);
  for (var i = 0; i < 3; i++) {
    final d = (i < x.length ? x[i] : 0) - (i < y.length ? y[i] : 0);
    if (d != 0) return d.sign;
  }
  return 0;
}
