import 'dart:async';
import 'dart:collection';
import 'dart:convert';

import 'package:flutter/foundation.dart';

import 'firmware.dart';
import 'hw_models.dart';
import 'link/ble_link.dart';
import 'link/http_link.dart';
import 'link/link.dart';
import 'link/serial_link.dart';
import 'models.dart';
import 'rapture_models.dart';
import 'zap_models.dart';

class LogLine {
  LogLine(this.text, {this.fromApp = false}) : time = DateTime.now();
  final DateTime time;
  final String text;
  final bool fromApp; // true = app event, false = device log over USB
}

/// One controller, reachable over USB and/or Wi-Fi.
class PumpDevice extends ChangeNotifier {
  PumpDevice(this.id);

  final String id;
  DeviceInfo? info;
  PumpStatus? status;
  PumpConfig? config;
  PumpConfig? activeConfig;
  DisplayConfig? display;

  /// Pin map (get_pins); null until read or on firmware without it.
  PinMap? pins;
  bool pinsUnsupported = false;

  /// zap_wizzarding controllers (power channels).
  ZapStatus? zapStatus;
  ZapConfig? zapConfig;

  /// Which program runs on the controller decides which screens the app shows.
  bool get isZap => info?.project == zapProject || zapStatus != null;

  // ------------------------------------------------------------ rapture (modular firmware)
  RaptureStatus? rapture;
  Map<String, dynamic>? preset; // the board's preset (pins, signals, images)
  RaptureHw? hw;
  bool get isRapture => info?.project == raptureProject || rapture != null;
  ScreenFrame? screen;

  SerialLink? _usb;
  ControllerLink? _wifi;
  ControllerLink? _cloud; // through the MQTT broker, from anywhere
  BleLink? _ble; // Bluetooth LE (S3, C3, C6), close by, no network needed
  StreamSubscription<String>? _usbLogSub;

  /// Last time a Bluetooth scan saw this board (null: never, e.g. an S2).
  DateTime? bleSeen;

  /// Which transport the user wants; falls back to the other one.
  LinkKind preferred = LinkKind.usb;

  String? lastError;
  DateTime? lastOk;
  bool _busy = false;
  bool _disposed = false;
  Timer? _timer;
  int _focus = 0;
  int _tick = 0;

  final log = ListQueue<LogLine>();
  static const _maxLog = 600;

  /// Name remembered from an earlier session (shown while offline).
  String? cachedName;

  String get name =>
      info?.name.isNotEmpty == true ? info!.name : (cachedName ?? id);
  SerialLink? get usb => _usb;
  ControllerLink? get wifi => _wifi;
  bool get hasUsb => _usb?.isOpen == true;
  bool get hasWifi => _wifi?.isOpen == true;
  bool get hasCloud => _cloud?.isOpen == true;
  bool get hasBle => _ble?.isOpen == true;
  bool get viaCloud => link?.kind == LinkKind.cloud;
  bool get viaBle => link?.kind == LinkKind.ble;

  /// Seen by a Bluetooth scan in the last two minutes (or connected now).
  bool get bleNearby =>
      hasBle ||
      (bleSeen != null &&
          DateTime.now().difference(bleSeen!) < const Duration(minutes: 2));

  ControllerLink? get link {
    if (preferred == LinkKind.usb && hasUsb) return _usb;
    if (preferred == LinkKind.wifi && hasWifi) return _wifi;
    if (preferred == LinkKind.ble && hasBle) return _ble;
    if (preferred == LinkKind.cloud && hasCloud) return _cloud;
    if (hasUsb) return _usb;
    if (hasWifi) return _wifi;
    if (hasBle) return _ble;
    return hasCloud ? _cloud : null; // only when not reachable directly
  }

  bool get online =>
      lastOk != null &&
      DateTime.now().difference(lastOk!) <
          Duration(seconds: viaCloud ? 25 : (viaBle ? 10 : 4));

  // ------------------------------------------------------------ links

  void attachUsb(SerialLink l) {
    if (identical(_usb, l)) return;
    _usbLogSub?.cancel();
    _usb?.close();
    _usb = l;
    _usbLogSub = l.logs.listen(_addDeviceLog);
    l.onClosed.then((_) {
      if (identical(_usb, l)) {
        _usb = null;
        addAppLog('USB отключён');
        notifyListeners();
      }
    });
    addAppLog('USB подключён: ${l.address}');
    _syncTime(l);
    _ensurePolling();
    notifyListeners();
  }

  void attachWifi(ControllerLink l) {
    if (_wifi?.address == l.address && hasWifi) {
      l.close();
      return;
    }
    _wifi?.close();
    _wifi = l;
    addAppLog('Wi-Fi: ${l.address}');
    _syncTime(l);
    _ensurePolling();
    notifyListeners();
  }

  void attachCloud(ControllerLink l) {
    if (_cloud != null) return;
    _cloud = l;
    addAppLog('Интернет: доступен через облако');
    _ensurePolling();
    notifyListeners();
  }

  void attachBle(BleLink l) {
    if (identical(_ble, l)) return;
    _ble?.close();
    _ble = l;
    bleSeen = DateTime.now();
    l.onClosed.then((_) {
      if (identical(_ble, l)) {
        _ble = null;
        addAppLog('Bluetooth отключён');
        notifyListeners();
      }
    });
    addAppLog('Bluetooth подключён');
    _syncTime(l);
    _ensurePolling();
    notifyListeners();
  }

  void dropBle() {
    final l = _ble;
    if (l == null) return;
    _ble = null;
    l.close();
    notifyListeners();
  }

  void dropCloud() {
    if (_cloud == null) return;
    _cloud?.close();
    _cloud = null;
    notifyListeners();
  }

  void dropWifi() {
    _wifi?.close();
    _wifi = null;
    notifyListeners();
  }

  void setPreferred(LinkKind k) {
    preferred = k;
    notifyListeners();
  }

  // ------------------------------------------------------------ log

  void _addDeviceLog(String line) {
    log.addLast(LogLine(line));
    while (log.length > _maxLog) {
      log.removeFirst();
    }
    notifyListeners();
  }

  void addAppLog(String line) {
    log.addLast(LogLine(line, fromApp: true));
    while (log.length > _maxLog) {
      log.removeFirst();
    }
  }

  // ------------------------------------------------------------ polling

  /// Detail page open -> poll fast.
  void focus(bool on) {
    _focus += on ? 1 : -1;
    _ensurePolling();
  }

  void _ensurePolling() {
    _timer ??= Timer.periodic(
      const Duration(milliseconds: 500),
      (_) => _poll(),
    );
  }

  Future<void> _poll() async {
    if (_disposed) return;
    _tick++;
    final fast = _focus > 0;
    // Local: 0.5 s on the detail page, 2 s in the list.
    // Bluetooth: 1 s and 4 s (a slower radio, shared with Wi-Fi on the board).
    // Internet: 2 s and 10 s (the broker's free traffic is limited).
    final cloud = viaCloud;
    final every = cloud
        ? (fast ? 4 : 20)
        : viaBle
        ? (fast ? 2 : 8)
        : (fast ? 1 : 4);
    if (_tick % every != 0) return;
    if (_busy || link == null) return;
    _busy = true;
    try {
      final fastInfo =
          _fastInfoUntil != null && DateTime.now().isBefore(_fastInfoUntil!);
      if (info == null || _tick % (fastInfo ? 4 : (cloud ? 120 : 20)) == 0) {
        await refreshInfo(quiet: true);
      }
      if (isRapture) {
        if (preset == null) await refreshPreset(quiet: true);
        if (hw == null) await refreshHw(quiet: true);
      } else {
        if (isZap ? zapConfig == null : config == null) {
          await refreshConfig(quiet: true);
        }
        if (pins == null && !pinsUnsupported && info != null) {
          await refreshPins(quiet: true);
        }
      }
      final d = await link!.request('status');
      _setStatus(d);
    } catch (e) {
      _onError(e, quiet: true);
    } finally {
      _busy = false;
    }
  }

  void _setStatus(dynamic d) {
    if (RaptureStatus.looksLike(d)) {
      final st = RaptureStatus.fromJson((d as Map).cast<String, dynamic>());
      final old = rapture;
      rapture = st;
      if (old != null &&
          st.rev.isNotEmpty &&
          (old.rev != st.rev || !mapEquals(old.parts, st.parts))) {
        _onRemoteChange(old, st);
      }
      _ok();
      return;
    }
    if (ZapStatus.looksLike(d)) {
      zapStatus = ZapStatus.fromJson((d as Map).cast<String, dynamic>());
      _ok();
      return;
    }
    if (!PumpStatus.looksLike(d)) return;
    status = PumpStatus.fromJson((d as Map).cast<String, dynamic>());
    _ok();
  }

  /// Something changed on the board (another app, a button, a reboot):
  /// read again what the screens show. Unsaved edits in the editors stay.
  void _onRemoteChange(RaptureStatus old, RaptureStatus now) {
    final rebooted = old.rev.split('/').first != now.rev.split('/').first;
    if (rebooted) hw = null; // maybe another firmware
    if (now.parts.isNotEmpty && preset != null) {
      _syncParts(old.parts, now.parts);
    } else if (old.revCfg != now.revCfg) {
      preset = null; // older firmware: the poll reads all of it again
    }
    if (old.rev.split('/').last != now.rev.split('/').last || rebooted) {
      refreshInfo(quiet: true);
      refreshDisplay().catchError((_) {});
    }
  }

  bool _syncing = false;

  /// Modular sync: fetch only the parts whose hash changed and merge them into
  /// the preset copy (another app, a button on the board, a lost connection).
  Future<void> _syncParts(
    Map<String, String> old,
    Map<String, String> now,
  ) async {
    if (_syncing) return;
    final changed = [
      for (final e in now.entries)
        if (old[e.key] != e.value) e.key,
    ];
    final gone = [
      for (final k in old.keys)
        if (k.startsWith('module:') && !now.containsKey(k)) k.substring(7),
    ];
    if (changed.isEmpty && gone.isEmpty) return;
    _syncing = true;
    try {
      final r = changed.isEmpty
          ? const <String, dynamic>{}
          : await command('get_preset', args: {'parts': changed});
      final p = preset == null ? null : Map<String, dynamic>.from(preset!);
      if (p == null || r is! Map) return;
      final mods = [
        for (final m in (p['modules'] as List? ?? const []))
          if (m is Map) m.cast<String, dynamic>(),
      ];
      for (final e in r.entries) {
        final k = '${e.key}';
        if (k.startsWith('module:')) {
          final id = k.substring(7);
          final i = mods.indexWhere((m) => m['id'] == id);
          final entry = (e.value as Map).cast<String, dynamic>();
          i >= 0 ? mods[i] = entry : mods.add(entry);
        } else if (k == 'modules') {
          // the list of ids: order and removals
          final ids = [for (final x in e.value as List) '$x'];
          mods.removeWhere((m) => !ids.contains(m['id']));
          mods.sort(
            (a, b) =>
                ids.indexOf('${a['id']}').compareTo(ids.indexOf('${b['id']}')),
          );
        } else {
          p[k] = e.value;
        }
      }
      mods.removeWhere((m) => gone.contains(m['id']));
      p['modules'] = mods;
      preset = p;
      addAppLog(
        'Синхронизировано: ${[...changed, for (final g in gone) '−module:$g'].join(', ')}',
      );
      notifyListeners();
    } catch (e) {
      preset = null; // could not merge: read everything again
    } finally {
      _syncing = false;
    }
  }

  /// New settings for one module: only it restarts on the board.
  Future<void> moduleSet(String id, Map<String, dynamic> params) async {
    await command(
      'mod_set',
      args: {'module': id, 'params': params},
      timeout: const Duration(seconds: 6),
    );
    final p = preset;
    if (p == null) return;
    final mods = [
      for (final m in (p['modules'] as List? ?? const []))
        if (m is Map) m.cast<String, dynamic>(),
    ];
    final i = mods.indexWhere((m) => m['id'] == id);
    if (i >= 0) {
      mods[i] = {...mods[i], ...params}..removeWhere((k, v) => v == null);
      preset = {...p, 'modules': mods};
      notifyListeners();
    }
  }

  void _ok() {
    lastOk = DateTime.now();
    lastError = null;
    notifyListeners();
  }

  void _onError(Object e, {bool quiet = false}) {
    lastError = e.toString();
    if (!quiet) addAppLog('Ошибка: $e');
    notifyListeners();
  }

  // ------------------------------------------------------------ commands

  Future<void> refreshInfo({bool quiet = false}) async {
    final l = link;
    if (l == null) return;
    try {
      final d = await l.request('info');
      if (d is Map) _setInfo(DeviceInfo.fromJson(d.cast<String, dynamic>()));
      _ok();
    } catch (e) {
      _onError(e, quiet: quiet);
      if (!quiet) rethrow;
    }
  }

  Future<void> refreshConfig({bool quiet = false}) async {
    final l = link;
    if (l == null) return;
    try {
      _setConfig(await l.request('get_config'));
      _ok();
    } catch (e) {
      _onError(e, quiet: quiet);
      if (!quiet) rethrow;
    }
  }

  void _setConfig(dynamic d) {
    if (d is! Map) return;
    final j = d.cast<String, dynamic>();
    if (ZapConfig.looksLike(j)) {
      zapConfig = ZapConfig.fromJson(j);
      return;
    }
    if (!j.containsKey('debounce_ms')) return;
    config = PumpConfig.fromJson(j);
    if (j['active'] is Map) {
      activeConfig = PumpConfig.fromJson(
        (j['active'] as Map).cast<String, dynamic>(),
      );
    }
  }

  /// Runs a command, logs it, updates status/config/info from the reply.
  Future<dynamic> command(
    String cmd, {
    Map<String, dynamic> args = const {},
    Duration timeout = const Duration(seconds: 3),
  }) async {
    final l = link;
    if (l == null) throw LinkException('нет связи с контроллером');
    try {
      final d = await l.request(cmd, args: args, timeout: timeout);
      addAppLog('→ $cmd ${args.isEmpty ? '' : args} : ok (${l.kind.label})');
      if (PumpStatus.looksLike(d) ||
          ZapStatus.looksLike(d) ||
          RaptureStatus.looksLike(d)) {
        _setStatus(d);
      }
      if (d is Map &&
          (d.containsKey('debounce_ms') || ZapConfig.looksLike(d))) {
        _setConfig(d);
      }
      if (d is Map && d.containsKey('wifi') && d.containsKey('fw')) {
        _setInfo(DeviceInfo.fromJson(d.cast<String, dynamic>()));
      }
      _ok();
      return d;
    } catch (e) {
      addAppLog('→ $cmd : $e');
      _onError(e, quiet: true);
      rethrow;
    }
  }

  Future<void> setMode(bool auto) =>
      command('set_mode', args: {'mode': auto ? 'auto' : 'off'});

  // ------------------------------------------------------------ zap_wizzarding

  Future<void> zapSwitch(int id, bool on) =>
      command('switch', args: {'ch': id, 'on': on});
  Future<void> zapTimer(int id, int seconds) =>
      command('timer', args: {'ch': id, 'seconds': seconds});
  Future<void> zapSetChannel(Map<String, dynamic> ch) async {
    await command('set_channel', args: ch);
    await command('status');
  }

  Future<void> zapDeleteChannel(int id) async {
    await command('delete_channel', args: {'ch': id});
    await command('status');
  }

  Future<void> zapSetPower(ZapPower p) =>
      command('set_power', args: p.toArgs());

  /// Simulator values: key -> number/bool, null = automatic; [reset] = all automatic.
  Future<void> zapSetInverterSim(
    Map<String, dynamic> values, {
    bool reset = false,
  }) async {
    await command(
      'set_inverter_sim',
      args: {'values': values, if (reset) 'reset': true},
    );
    await command('status');
  }

  Future<void> zapSetInverter(InverterConfig c) =>
      command('set_inverter', args: c.toArgs());

  /// Start the pump now (like the GPIO10 button): runs until the shutdown condition.
  Future<void> start() => command('start');

  /// Stop the pump now: restarts after the pause, or waits if the pause is 0.
  Future<void> stop() => command('stop');
  Future<void> saveConfig(PumpConfig c) =>
      command('set_config', args: c.toArgs());
  Future<void> rename(String n) => command('set_name', args: {'name': n});

  Future<List<WifiNetwork>> scanWifi() async {
    final d = await command('wifi_scan', timeout: const Duration(seconds: 25));
    final list = (d is Map ? d['networks'] : null) as List? ?? const [];
    return [
      for (final n in list)
        if (n is Map) WifiNetwork.fromJson(n.cast<String, dynamic>()),
    ];
  }

  /// The controller shows the time; send ours (and the time zone) on every new link.
  Future<void> _syncTime(ControllerLink l) async {
    await Future.delayed(const Duration(milliseconds: 300));
    final now = DateTime.now();
    try {
      await l.request(
        'set_time',
        args: {
          'epoch_ms': now.millisecondsSinceEpoch,
          'tz_offset_min': now.timeZoneOffset.inMinutes,
        },
      );
    } catch (_) {
      // older firmware without a clock: ignore
    }
  }

  void _setInfo(DeviceInfo i) {
    // another firmware (update / other program): read the pin map again
    if (info != null && (info!.fw != i.fw || info!.project != i.project)) {
      pins = null;
      pinsUnsupported = false;
      preset = null;
      hw = null;
      rapture = null;
    }
    info = i;
  }

  // ------------------------------------------------------------ rapture

  Future<void> refreshPreset({bool quiet = false}) async {
    final l = link;
    if (l == null) return;
    try {
      final d = await l.request('get_preset');
      if (d is Map) preset = d.cast<String, dynamic>();
      _ok();
    } catch (e) {
      _onError(e, quiet: quiet);
      if (!quiet) rethrow;
    }
  }

  /// Module catalogs by firmware ("modules_ref" id): fetched once, in slices.
  static final Map<String, List<ModType>> _catalogs = {};

  static Future<List<ModType>> _moduleCatalog(ControllerLink l, Map ref) async {
    final id = '${ref['id']}';
    final size = (ref['size'] as num?)?.toInt() ?? 0;
    final known = _catalogs[id];
    if (known != null) return known;
    final text = StringBuffer();
    var off = 0;
    while (off < size) {
      final d = await l.request(
        'mod_catalog',
        args: {'off': off, 'len': 3072},
        timeout: const Duration(seconds: 5),
      );
      final t = d is Map ? '${d['text'] ?? ''}' : '';
      if (t.isEmpty) break;
      text.write(t);
      off += utf8.encode(t).length;
    }
    final list = [
      for (final m in (jsonDecode(text.toString()) as List))
        if (m is Map) ModType.fromJson(m.cast<String, dynamic>()),
    ];
    return _catalogs[id] = list;
  }

  Future<void> refreshHw({bool quiet = false}) async {
    final l = link;
    if (l == null) return;
    try {
      final d = await l.request('get_hw');
      if (d is Map) {
        final j = d.cast<String, dynamic>();
        final ref = j['modules_ref'];
        hw = RaptureHw.fromJson(
          j,
          catalog: ref is Map ? await _moduleCatalog(l, ref) : null,
        );
      }
      _ok();
    } catch (e) {
      _onError(e, quiet: quiet);
      if (!quiet) rethrow;
    }
  }

  /// Replaces the whole preset; the board checks it and answers with an error
  /// naming the problem (pin used twice, no ADC on that pin, ...).
  Future<void> setPreset(Map<String, dynamic> p) async {
    final d = await command(
      'set_preset',
      args: {'preset': p},
      timeout: const Duration(seconds: 10),
    );
    if (d is Map) preset = d.cast<String, dynamic>();
    await refreshHw(quiet: true);
    notifyListeners();
  }

  /// Sends only what changed between [base] and [next]: one module's settings
  /// restart only that module; changed parts go as a patch; else the whole preset.
  /// Returns what was done, for the user.
  Future<String> applyPresetChanges(
    Map<String, dynamic> base,
    Map<String, dynamic> next,
  ) async {
    bool eq(a, b) => jsonEncode(a) == jsonEncode(b);
    final keys = {...base.keys, ...next.keys};
    final changed = [
      for (final k in keys)
        if (!eq(base[k], next[k])) k,
    ];
    if (changed.isEmpty) return 'Нечего применять';
    if (changed.length == 1 && changed.first == 'modules') {
      final a = [
        for (final m in (base['modules'] as List? ?? const []))
          (m as Map).cast<String, dynamic>(),
      ];
      final b = [
        for (final m in (next['modules'] as List? ?? const []))
          (m as Map).cast<String, dynamic>(),
      ];
      final sameShape =
          a.length == b.length &&
          [
            for (var i = 0; i < a.length; i++)
              a[i]['id'] == b[i]['id'] && a[i]['type'] == b[i]['type'],
          ].every((x) => x);
      if (sameShape) {
        final names = <String>[];
        for (var i = 0; i < a.length; i++) {
          if (eq(a[i], b[i])) continue;
          // removed keys go as null (deleted on the board)
          final params = <String, dynamic>{
            ...b[i],
            for (final k in a[i].keys)
              if (!b[i].containsKey(k)) k: null,
          };
          await moduleSet('${b[i]['id']}', params);
          names.add('${b[i]['name'] ?? b[i]['id']}');
        }
        return 'Перезапущены только изменённые модули: ${names.join(', ')}';
      }
    }
    const parts = {'name', 'pins', 'signals', 'images', 'modules'};
    if (changed.every(parts.contains)) {
      final d = await command(
        'patch_preset',
        args: {for (final k in changed) k: next[k]},
        timeout: const Duration(seconds: 10),
      );
      if (d is Map) preset = d.cast<String, dynamic>();
      await refreshHw(quiet: true);
      notifyListeners();
      return 'Отправлены только изменённые разделы: ${changed.join(', ')}';
    }
    await setPreset(next);
    return 'Пресет применён целиком';
  }

  Future<void> setSignal(String id, Object value) =>
      command('set_signal', args: {'sig': id, 'value': value});

  /// Live effect on a strip (not saved); hold 0 = until cleared.
  Future<void> led(
    int gpio,
    Map<String, dynamic> fx, {
    List<int>? seg,
    int holdMs = 0,
  }) => command(
    'led',
    args: {'pin': gpio, 'fx': fx, 'seg': ?seg, 'hold_ms': holdMs},
  );

  Future<void> ledPixels(
    int gpio,
    String hex, {
    int from = 0,
    int holdMs = 0,
  }) => command(
    'led_pixels',
    args: {'pin': gpio, 'px': hex, 'from': from, 'hold_ms': holdMs},
  );

  Future<void> ledClear(int gpio) => command('led_clear', args: {'pin': gpio});

  /// What a strip shows now (quiet: polled by the studio preview).
  Future<LedFrame?> ledFrame(int gpio) async {
    final l = link;
    if (l == null) return null;
    final d = await l.request('led_frame', args: {'pin': gpio});
    return d is Map ? LedFrame.fromJson(d.cast<String, dynamic>()) : null;
  }

  // ------------------------------------------------------------ pins

  Future<void> refreshPins({bool quiet = false}) async {
    final l = link;
    if (l == null) return;
    try {
      final d = await l.request('get_pins');
      if (d is Map) pins = PinMap.fromJson(d.cast<String, dynamic>());
      _ok();
    } catch (e) {
      if (e.toString().contains('unknown')) {
        pinsUnsupported = true; // older firmware
        notifyListeners();
        return;
      }
      _onError(e, quiet: quiet);
      if (!quiet) rethrow;
    }
  }

  /// Changes pins on the fly; the controller checks the whole plan and
  /// answers with the new pin map (or an error naming the conflict).
  Future<void> setPins(Map<String, dynamic> args) async {
    final d = await command(
      'set_pins',
      args: args,
      timeout: const Duration(seconds: 6),
    );
    if (d is Map) pins = PinMap.fromJson(d.cast<String, dynamic>());
    if (isZap) await refreshConfig(quiet: true);
    notifyListeners();
  }

  /// Label of a pump function pin, e.g. "GPIO14" (follows the pin settings).
  String gpio(String fn) {
    final p =
        pins?.pump.pinOf(fn) ??
        const {
          'pressure': 14,
          'button': 10,
          'pump': 15,
          'state': 8,
          'adc': 13,
        }[fn] ??
        0;
    return p == 0 ? 'не подключён' : 'GPIO$p';
  }

  /// Wi-Fi signal + internet check; asking speeds up sampling on the controller.
  Future<NetLive?> netLive({int samples = 120}) async {
    final l = link;
    if (l == null) return null;
    final d = await l.request('net_live', args: {'samples': samples});
    if (d is Map) return NetLive.fromJson(d.cast<String, dynamic>());
    return null;
  }

  Future<void> refreshDisplay() async {
    final d = await command('get_display');
    if (d is Map) display = DisplayConfig.fromJson(d.cast<String, dynamic>());
    notifyListeners();
  }

  Future<void> saveDisplay(DisplayConfig c) async {
    final d = await command('set_display', args: c.toArgs());
    if (d is Map) display = DisplayConfig.fromJson(d.cast<String, dynamic>());
    notifyListeners();
  }

  Future<void> wakeScreen() => command('display_wake');

  /// Live picture of the OLED (quiet: polled by the preview).
  Future<void> refreshScreen() async {
    final l = link;
    if (l == null) return;
    try {
      final d = await l.request('get_screen');
      if (d is Map) {
        screen = ScreenFrame.fromJson(d.cast<String, dynamic>());
        notifyListeners();
      }
    } catch (_) {}
  }

  /// Saves a network on the controller; [connect] switches to it right away.
  Future<void> addWifi(String ssid, String pass, {bool connect = true}) async {
    await command(
      'wifi_add',
      args: {'ssid': ssid, 'pass': pass, 'connect': connect},
    );
    _watchWifi();
  }

  Future<void> removeWifi(String ssid) async {
    await command('wifi_remove', args: {'ssid': ssid});
    _watchWifi();
  }

  Future<void> connectWifi(String ssid) async {
    await command('wifi_connect', args: {'ssid': ssid});
    _watchWifi();
  }

  Future<void> forgetWifi() async {
    await command('wifi_forget');
    _watchWifi();
  }

  /// Wi-Fi changes take a few seconds: refresh info often for a while so the
  /// new IP shows up and the app can attach over Wi-Fi.
  void _watchWifi() =>
      _fastInfoUntil = DateTime.now().add(const Duration(seconds: 40));
  DateTime? _fastInfoUntil;

  // ------------------------------------------------------------ firmware update (OTA)

  /// Null when idle; otherwise what the update is doing right now.
  String? otaStage;
  double otaProgress = 0;

  bool get canUpdateOverWifi => _wifi is HttpLink && hasWifi;

  /// The board downloads [url] itself ("ota_url", rapture 1.0.16+), over any
  /// link: Wi-Fi or the cloud. Waits for the reboot and the new [version].
  Future<String> updateFromUrl(String url, String version) async {
    void stage(String s, [double p = 0]) {
      otaStage = s;
      otaProgress = p;
      notifyListeners();
    }

    final oldFw = info?.fw ?? '';
    try {
      stage('Плата скачивает прошивку', 0);
      addAppLog('OTA по ссылке: $url');
      await command(
        'ota_url',
        args: {'url': url},
        timeout: const Duration(seconds: 15),
      );
      final deadline = DateTime.now().add(const Duration(minutes: 5));
      var rebooting = false;
      DeviceInfo? got;
      while (DateTime.now().isBefore(deadline)) {
        await Future.delayed(const Duration(seconds: 3));
        final l = link;
        if (l == null) {
          stage('Ждём контроллер…', 1);
          continue;
        }
        try {
          final d = await l.request(
            'info',
            timeout: const Duration(seconds: 5),
          );
          if (d is! Map) continue;
          got = DeviceInfo.fromJson(d.cast<String, dynamic>());
          info = got;
          final st = got.otaUrlState;
          if (!rebooting && got.otaProgressPct >= 0 && st == 'downloading') {
            stage('Плата скачивает прошивку', got.otaProgressPct / 100);
            continue;
          }
          if (!rebooting &&
              st.isNotEmpty &&
              st != 'downloading' &&
              !st.startsWith('installed')) {
            throw LinkException('плата не смогла обновиться: $st');
          }
          if (got.fw == version && !got.otaPending) break; // confirmed
          if (got.fw == version) {
            stage('Новая прошивка проверяет себя (ULP, Wi-Fi)…', 1);
          } else if (got.otaRolledBack && got.fw == oldFw && rebooting) {
            break;
          }
        } on LinkException {
          rethrow;
        } catch (_) {
          rebooting = true;
          stage('Контроллер перезагружается…', 1);
        }
      }
      if (got != null && got.fw == version) {
        final msg =
            'Прошивка обновлена из интернета: ${got.fw}'
            '${got.otaPending ? ', ещё проверяется' : ''}';
        addAppLog('OTA: $msg');
        return msg;
      }
      if (got != null && got.otaRolledBack) {
        throw LinkException(
          'новая прошивка не прошла проверку, контроллер вернул прежнюю (${got.fw})',
        );
      }
      throw LinkException('за 5 минут контроллер не показал версию $version');
    } finally {
      otaStage = null;
      otaProgress = 0;
      notifyListeners();
    }
  }

  /// Sends [img] over Wi-Fi, waits for the reboot and checks the new version runs.
  /// Returns a human-readable result; throws on failure.
  Future<String> updateFirmware(
    FirmwareImage img, {
    bool allowOther = false,
  }) async {
    final link = _wifi;
    if (link is! HttpLink || !link.isOpen) {
      throw LinkException('нужна связь по Wi-Fi');
    }
    final mine = info?.chipTarget;
    if (mine != null && idfChip(mine) != img.chip) {
      throw LinkException(
        'файл собран для ${img.chip.toUpperCase()}, а на «$name» ${mine.toUpperCase()}',
      );
    }
    final oldStamp = info?.buildStamp;
    void stage(String s, [double p = 0]) {
      otaStage = s;
      otaProgress = p;
      notifyListeners();
    }

    try {
      stage('Отправка прошивки', 0);
      addAppLog(
        'OTA: отправляю ${img.fileName} (${img.version}, ${img.buildStamp}, ${img.size ~/ 1024} КБ)',
      );
      final r = await link.uploadFirmware(
        img.bytes,
        allowOther: allowOther,
        onProgress: (p) => stage('Отправка прошивки', p),
      );
      addAppLog(
        'OTA: контроллер записал прошивку ${r['version']}, перезагружается',
      );

      stage('Контроллер перезагружается', 1);
      await Future.delayed(const Duration(seconds: 4));

      // Wait for the new firmware: it confirms itself after ~10 s once Wi-Fi is back,
      // or the bootloader rolls back to the old one.
      final deadline = DateTime.now().add(const Duration(seconds: 120));
      DeviceInfo? got;
      while (DateTime.now().isBefore(deadline)) {
        try {
          final d = await link.request(
            'info',
            timeout: const Duration(seconds: 2),
          );
          if (d is Map) {
            got = DeviceInfo.fromJson(d.cast<String, dynamic>());
            info = got;
            final isNew =
                got.buildStamp == img.buildStamp && got.fw == img.version;
            if (isNew && !got.otaPending) break; // confirmed
            if (!isNew && got.buildStamp == oldStamp && got.otaRolledBack) {
              break; // rolled back
            }
            stage(
              isNew
                  ? 'Новая прошивка проверяет себя (ULP, Wi-Fi)…'
                  : 'Ждём контроллер…',
              1,
            );
          }
        } catch (_) {
          stage('Ждём контроллер…', 1);
        }
        await Future.delayed(const Duration(seconds: 2));
      }
      if (got == null) {
        throw LinkException('контроллер не вернулся в сеть за 2 минуты');
      }
      if (got.buildStamp == img.buildStamp && got.fw == img.version) {
        final msg =
            'Прошивка обновлена: ${got.fw} (сборка ${got.buildStamp})'
            '${got.otaPending ? ', ещё проверяется' : ''}';
        addAppLog('OTA: $msg');
        return msg;
      }
      throw LinkException(
        'новая прошивка не прошла проверку, контроллер вернул прежнюю (${got.fw})',
      );
    } catch (e) {
      addAppLog('OTA: ошибка: $e');
      rethrow;
    } finally {
      otaStage = null;
      notifyListeners();
    }
  }

  @override
  void notifyListeners() {
    if (!_disposed) super.notifyListeners();
  }

  @override
  void dispose() {
    _disposed = true;
    _timer?.cancel();
    _usbLogSub?.cancel();
    _usb?.close();
    _wifi?.close();
    _ble?.close();
    _cloud?.close();
    super.dispose();
  }
}
