/// Data from the controller's JSON API (see pump_controller/main/api.c).
library;

import 'dart:convert';
import 'dart:typed_data';

int _i(dynamic v) => v is num ? v.toInt() : 0;
bool _b(dynamic v) => v == true;
String _s(dynamic v) => v is String ? v : '';
Map<String, dynamic> _m(dynamic v) =>
    v is Map ? v.cast<String, dynamic>() : const {};

class SavedWifi {
  SavedWifi.fromJson(Map<String, dynamic> j)
    : ssid = _s(j['ssid']),
      secure = _b(j['secure']);
  final String ssid;
  final bool secure;
}

class WifiInfo {
  WifiInfo.fromJson(Map<String, dynamic> j)
    : saved = [
        for (final n in (j['saved'] as List? ?? const []))
          if (n is Map) SavedWifi.fromJson(n.cast<String, dynamic>()),
      ],
      maxSaved = j['max_saved'] is num ? (j['max_saved'] as num).toInt() : 1,
      configured = _b(j['configured']),
      ssid = _s(j['ssid']),
      connected = _b(j['connected']),
      ip = _s(j['ip']),
      rssi = _i(j['rssi']),
      apActive = _b(j['ap_active']),
      apSsid = _s(j['ap_ssid']),
      apIp = _s(j['ap_ip']),
      mdns = _s(j['mdns']),
      internet = j['internet'] is num ? (j['internet'] as num).toInt() : null;

  /// 1 = internet works, 0 = no internet, -1 = not checked yet, null = old firmware.
  final int? internet;

  /// Networks stored on the controller (passwords never leave it).
  final List<SavedWifi> saved;
  final int maxSaved;
  final bool configured;

  /// Network the controller is connected to, or currently trying.
  final String ssid;
  final bool connected;
  final String ip;
  final int rssi;
  final bool apActive;
  final String apSsid;
  final String apIp;
  final String mdns;
}

class DeviceInfo {
  DeviceInfo.fromJson(Map<String, dynamic> j)
    : id = _s(j['id']),
      name = _s(j['name']),
      model = _s(j['model']),
      fw = _s(j['fw']),
      project = _s(j['project']),
      idf = _s(j['idf']),
      build = _s(j['build']),
      date = _s(j['date']),
      otaPartition = _s(_m(j['ota'])['partition']),
      otaPending = _s(_m(j['ota'])['state']) == 'pending_verify',
      otaRolledBack = _b(_m(j['ota'])['last_update_rolled_back']),
      otaMaxSize = _i(_m(j['ota'])['max_size']),
      otaProgressPct = _i(_m(j['ota'])['progress']),
      otaUrlState = _s(_m(j['ota'])['url_state']),
      resetReason = _s(j['reset_reason']),
      freeHeap = _i(j['free_heap']),
      cloud = j['cloud'] is Map ? (j['cloud'] as Map) : null,
      health = _m(j['health']),
      wifi = WifiInfo.fromJson(_m(j['wifi']));

  final String id;
  final String name;
  final String model;
  final String fw;

  /// ESP-IDF project name of the running program, e.g. pump_controller.
  final String project;
  final String idf;
  final String build;
  final String date;
  final String otaPartition;
  final bool otaPending; // new firmware is running but not confirmed yet
  final bool
  otaRolledBack; // the last update failed and the old firmware came back
  final int otaMaxSize;
  final int otaProgressPct; // 0..100 while an update is being received, -1 idle
  final String
  otaUrlState; // last "ota_url": downloading / installed ... / why it failed
  final String resetReason;

  /// Hang protection: watchdogs and the last hang ("last_hang": reason, log).
  final Map<String, dynamic> health;
  Map<String, dynamic>? get lastHang => health['last_hang'] is Map
      ? (health['last_hang'] as Map).cast<String, dynamic>()
      : null;

  /// Remote access state (get_cloud), null on firmware without it.
  final Map? cloud;
  bool get cloudConnected => cloud?['connected'] == true;

  String get buildStamp => '$date $build';

  /// ESP-IDF target of the controller, from the model ("lolin_s3_mini_zap" ->
  /// esp32s3); null for firmware that does not say.
  String? get chipTarget {
    if (model.startsWith('wroom_esp32_')) return 'esp32'; // classic ESP32
    // S3 with 8 MB octal PSRAM (N16R8 / N8R8): its own build
    if (model.contains('_s3_n16r8_')) return 'esp32s3_n16r8';
    final m = RegExp(r'_(s2|s3|c3|c6)_').firstMatch(model);
    return m == null ? null : 'esp32${m.group(1)}';
  }

  final int freeHeap;
  final WifiInfo wifi;
}

/// What the ULP is doing (see pump_controller/main/ulp/main.c).
enum PumpPhase { run, stopped, modeOff, unknown }

PumpPhase _phase(String s) => switch (s) {
  'run' => PumpPhase.run,
  'stopped' => PumpPhase.stopped,
  'mode_off' => PumpPhase.modeOff,
  _ => PumpPhase.unknown,
};

class PumpStatus {
  PumpStatus.fromJson(Map<String, dynamic> j)
    : raw = j,
      pumpOn = _b(j['pump_on']),
      phase = _phase(_s(j['phase'])),
      mode = _s(j['mode']),
      pressure = _b(_m(j['inputs'])['pressure']),
      startBtn = _b(_m(j['inputs'])['force_btn']),
      stateOn = _b(_m(j['inputs'])['state_on']),
      analogOk = _b(_m(j['analog13'])['ok']),
      analogRaw = _i(_m(j['analog13'])['raw']),
      analogMv = _i(_m(j['analog13'])['mv']),
      analogMaxRaw = _i(_m(j['analog13'])['max_raw']),
      time = _i(j['time']),
      usb = _i(j['usb']),
      screenOn = _b(j['screen_on']),
      phaseMs = _i(j['phase_ms']),
      noPressureMs = _i(j['no_pressure_ms']),
      shutdownInMs = _i(j['shutdown_in_ms']),
      pauseLeftMs = _i(j['pause_left_ms']),
      startReason = _s(j['start_reason']),
      stopReason = _s(j['stop_reason']),
      starts = _i(j['starts']),
      dryCount = _i(j['dry_count']),
      lowLevelMs = _i(j['low_level_ms']),
      lowCount = _i(j['low_count']),
      adcFresh = _b(j['adc_fresh']),
      totalOnS = _i(j['total_on_s']),
      ulpAlive = _b(_m(j['ulp'])['alive']),
      ulpHeartbeat = _i(_m(j['ulp'])['heartbeat']),
      ulpUptimeMs = _i(_m(j['ulp'])['uptime_ms']),
      ulpAttached = _b(_m(j['ulp'])['attached_after_reboot']),
      mainUptimeMs = _i(j['main_uptime_ms']);

  final Map<String, dynamic> raw;
  final bool pumpOn;
  final PumpPhase phase;
  final String mode;

  /// GPIO14 = 0: the hydrophore pressure switch reports pressure.
  final bool pressure;

  /// GPIO10 = 0: start button pressed.
  final bool startBtn;
  final bool stateOn; // GPIO8

  /// GPIO13 analog input (simulation for now).
  final bool analogOk;
  final int analogRaw; // -1 = never read
  final int analogMv; // -1 = no calibration
  final int analogMaxRaw;

  /// Controller clock, Unix seconds (0 = not set).
  final int time;

  /// 0 = no USB host, 1 = cable, 2 = a program has the port open.
  final int usb;
  final bool screenOn;

  /// Time in the current phase (running / stopped).
  final int phaseMs;

  /// Running: how long there has been no pressure.
  final int noPressureMs;

  /// Running without pressure: the pump switches off in this time (0 = not counting).
  final int shutdownInMs;

  /// Stopped: automatic restart in this time (0 = waits for a manual start).
  final int pauseLeftMs;

  /// power / auto / button / app / mode
  final String startReason;

  /// none / no_pressure / max_run / app
  final String stopReason;
  final int starts;
  final int dryCount;

  /// Running: time the GPIO13 level has been below the minimum.
  final int lowLevelMs;
  final int lowCount;
  final bool adcFresh;
  final int totalOnS;
  final bool ulpAlive;
  final int ulpHeartbeat;
  final int ulpUptimeMs;
  final bool ulpAttached;
  final int mainUptimeMs;

  bool get isAuto => mode == 'auto';
  bool get isRunning => phase == PumpPhase.run;
  bool get isStopped => phase == PumpPhase.stopped;

  /// Stopped by the shutdown condition (no pressure).
  bool get dryStop =>
      isStopped && (stopReason == 'no_pressure' || stopReason == 'low_level');

  /// Status replies are recognised by these keys (start/stop return a status).
  static bool looksLike(dynamic d) =>
      d is Map && d.containsKey('pump_on') && d.containsKey('ulp');
}

class PumpConfig {
  PumpConfig({
    required this.mode,
    required this.debounceMs,
    required this.checkMs,
    required this.maxRunMs,
    required this.pauseMs,
    this.adcMinMv = 0,
    this.adcDelayMs = 5000,
  });

  PumpConfig.fromJson(Map<String, dynamic> j)
    : mode = _s(j['mode']),
      debounceMs = _i(j['debounce_ms']),
      checkMs = _i(j['check_ms']),
      maxRunMs = _i(j['max_run_ms']),
      pauseMs = _i(j['pause_ms']),
      adcMinMv = _i(j['adc_min_mv']),
      adcDelayMs = _i(j['adc_delay_ms']);

  final String mode;
  final int debounceMs;

  /// Shutdown condition: no pressure (GPIO14 = 0) for this long -> pump off.
  final int checkMs;

  /// Maximum running time, 0 = no limit.
  final int maxRunMs;

  /// Restart after a shutdown, 0 = wait for the button / app.
  final int pauseMs;

  /// GPIO13 level below this (mV) -> pump off, like no pressure; 0 = off.
  final int adcMinMv;

  /// ... after being below for this long.
  final int adcDelayMs;

  Map<String, dynamic> toArgs() => {
    'mode': mode,
    'debounce_ms': debounceMs,
    'check_ms': checkMs,
    'max_run_ms': maxRunMs,
    'pause_ms': pauseMs,
    'adc_min_mv': adcMinMv,
    'adc_delay_ms': adcDelayMs,
  };
}

/// What the controller's OLED shows (get_display / set_display).
class DisplayConfig {
  DisplayConfig({
    required this.items,
    required this.timeoutS,
    required this.contrast,
    required this.logLines,
    required this.wake,
    this.allItems = const [],
    this.tzOffsetMin = 0,
    this.screenOn = true,
    this.pageS,
    this.dimS,
    this.dimLevel,
    this.wakeOnChange,
  });

  DisplayConfig.fromJson(Map<String, dynamic> j)
    : items = [for (final x in (j['items'] as List? ?? const [])) '$x'],
      allItems = [for (final x in (j['all_items'] as List? ?? const [])) '$x'],
      timeoutS = _i(j['timeout_s']),
      contrast = _i(j['contrast']),
      logLines = _i(j['log_lines']),
      wake = [for (final x in (j['wake'] as List? ?? const [])) '$x'],
      tzOffsetMin = _i(j['tz_offset_min']),
      screenOn = _b(j['screen_on']),
      pageS = j['page_s'] is num ? _i(j['page_s']) : null,
      dimS = j['dim_s'] is num ? _i(j['dim_s']) : null,
      dimLevel = j['dim_level'] is num ? _i(j['dim_level']) : null,
      wakeOnChange = j['wake_on_change'] is bool
          ? j['wake_on_change'] as bool
          : null;

  final List<String> items;

  /// Everything this controller's program can show, in drawing order.
  final List<String> allItems;
  final int timeoutS; // 0 = always on
  final int contrast; // 0..255
  final int logLines; // 1..4
  final List<String> wake;
  final int tzOffsetMin;
  final bool screenOn;

  /// rapture only (null on older programs): page flip period, dim after / to,
  /// wake when a shown signal changes.
  final int? pageS, dimS, dimLevel;
  final bool? wakeOnChange;

  Map<String, dynamic> toArgs() => {
    'items': items,
    'timeout_s': timeoutS,
    'contrast': contrast,
    'log_lines': logLines,
    'wake': wake,
    'page_s': ?pageS,
    'dim_s': ?dimS,
    'dim_level': ?dimLevel,
    'wake_on_change': ?wakeOnChange,
  };
}

/// Screen items in the order the controller draws them: (id, label, hint).
const displayItems = <(String, String, String)>[
  ('signals', 'Сигналы', 'отмеченные «показывать на экране»'),
  ('name', 'Название контроллера', ''),
  (
    'power',
    'Напряжение и разгрузка',
    'вольты, шкала и какие приоритеты отключены',
  ),
  (
    'channels',
    'Каналы',
    'по строке на канал: имя, состояние, приоритет (L/H/A)',
  ),
  ('pump', 'Состояние насоса', 'работает / отключён и почему'),
  (
    'bar',
    'Шкала до отключения',
    'время до отключения без давления или до перезапуска',
  ),
  ('signals', 'Сигналы', 'по строке на сигнал с пометкой «показывать»'),
  ('wifi', 'Wi-Fi: сеть и уровень', 'имя сети и сигнал в дБм'),
  ('conn', 'Подключение Wi-Fi / USB', ''),
  ('ip', 'IP-адрес', ''),
  ('time', 'Время и дата', 'из интернета или из приложения'),
  ('pin14', 'Вход давления', ''),
  ('pin10', 'Кнопка пуска', ''),
  ('pin15', 'Выход насоса', ''),
  ('pin8', 'Вход состояния', ''),
  ('adc13', 'Аналоговый вход', 'милливольты и шкала'),
  ('logs', 'Логи', 'последние строки'),
];

const wakeEvents = <(String, String)>[
  ('channel', 'Канал включился или отключился'),
  ('shed', 'Началась или закончилась разгрузка по напряжению'),
  ('pressure', 'Гидрофор отключил насос (появилось давление)'),
  ('pump', 'Насос включился или отключился '),
  ('button', 'Нажата кнопка пуска'),
];

/// Current OLED picture: 128x64, page-major (each byte = 8 vertical pixels).
class ScreenFrame {
  ScreenFrame.fromJson(Map<String, dynamic> j)
    : on = _b(j['on']),
      page = _i(j['page']),
      pages = _i(j['pages']),
      pixels = base64Decode(_s(j['fb']));

  final bool on;
  final int page;
  final int pages;
  final Uint8List pixels;

  bool pixel(int x, int y) {
    final i = (y >> 3) * 128 + x;
    return i < pixels.length && (pixels[i] >> (y & 7)) & 1 == 1;
  }
}

class WifiNetwork {
  WifiNetwork.fromJson(Map<String, dynamic> j)
    : ssid = _s(j['ssid']),
      rssi = _i(j['rssi']),
      secure = _b(j['secure']),
      saved = _b(j['saved']);
  final String ssid;
  final int rssi;
  final bool secure;
  final bool saved;
}

// ---------------------------------------------------------------- texts (RU)

String phaseTitle(PumpPhase p) => switch (p) {
  PumpPhase.run => 'Насос работает',
  PumpPhase.stopped => 'Насос отключён',
  PumpPhase.modeOff => 'Режим ВЫКЛ',
  PumpPhase.unknown => '…',
};

String startReasonText(String r) => switch (r) {
  'power' => 'включён при подаче питания',
  'auto' => 'перезапущен после паузы',
  'button' => 'запущен кнопкой',
  'app' => 'запущен из приложения',
  'mode' => 'запущен при включении режима «Авто»',
  _ => r,
};

String stopReasonText(String r) => switch (r) {
  'no_pressure' => 'не было давления (условие отключения)',
  'max_run' => 'истекло максимальное время работы',
  'app' => 'остановлен из приложения',
  'low_level' => 'низкий уровень на аналоговом входе',
  'none' => '',
  _ => r,
};

String resetReasonText(String r) => switch (r) {
  'power_on' => 'включение питания',
  'external' => 'кнопка RST',
  'software' => 'программная перезагрузка',
  'panic' => 'сбой программы',
  'int_wdt' || 'task_wdt' || 'wdt' => 'сторожевой таймер',
  'brownout' => 'просадка питания',
  'usb' => 'USB',
  _ => r,
};

String fmtDuration(int ms) {
  final s = ms ~/ 1000;
  if (s < 60) return '$s с';
  if (s < 3600) {
    return '${s ~/ 60} мин ${(s % 60).toString().padLeft(2, '0')} с';
  }
  if (s < 86400) {
    return '${s ~/ 3600} ч ${((s ~/ 60) % 60).toString().padLeft(2, '0')} мин';
  }
  return '${s ~/ 86400} д ${(s ~/ 3600) % 24} ч';
}
