import 'dart:async';
import 'dart:collection';

import 'package:flutter/foundation.dart';

import 'firmware.dart';
import 'hw_models.dart';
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
  StreamSubscription<String>? _usbLogSub;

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
  bool get viaCloud => link?.kind == LinkKind.cloud;

  ControllerLink? get link {
    if (preferred == LinkKind.usb && hasUsb) return _usb;
    if (preferred == LinkKind.wifi && hasWifi) return _wifi;
    if (preferred == LinkKind.cloud && hasCloud) return _cloud;
    if (hasUsb) return _usb;
    if (hasWifi) return _wifi;
    return hasCloud ? _cloud : null; // only when not reachable directly
  }

  bool get online =>
      lastOk != null &&
      DateTime.now().difference(lastOk!) <
          Duration(seconds: viaCloud ? 25 : 4);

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
    // Internet: 2 s and 10 s (the broker's free traffic is limited).
    final cloud = viaCloud;
    if (_tick % (cloud ? (fast ? 4 : 20) : (fast ? 1 : 4)) != 0) return;
    if (_busy || link == null) return;
    _busy = true;
    try {
      final fastInfo =
          _fastInfoUntil != null && DateTime.now().isBefore(_fastInfoUntil!);
      if (info == null ||
          _tick % (fastInfo ? 4 : (cloud ? 120 : 20)) == 0) {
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
      rapture = RaptureStatus.fromJson((d as Map).cast<String, dynamic>());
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

  Future<void> refreshHw({bool quiet = false}) async {
    final l = link;
    if (l == null) return;
    try {
      final d = await l.request('get_hw');
      if (d is Map) hw = RaptureHw.fromJson(d.cast<String, dynamic>());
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
    _cloud?.close();
    super.dispose();
  }
}
