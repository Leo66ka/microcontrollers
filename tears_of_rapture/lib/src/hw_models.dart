// Pin map of a controller (get_pins) and live Wi-Fi / internet state (net_live).

class BoardPin {
  BoardPin({
    required this.gpio,
    this.reserved,
    this.note,
    required this.rtc,
    required this.adc,
  });

  factory BoardPin.fromJson(Map<String, dynamic> j) => BoardPin(
    gpio: (j['gpio'] as num).toInt(),
    reserved: j['reserved'] as String?,
    note: j['note'] as String?,
    rtc: j['rtc'] == true,
    adc: (j['adc'] as num?)?.toInt() ?? 0,
  );

  final int gpio;
  final String? reserved; // why the pin should not be used, or null
  final String? note; // usable, with a caveat (strapping pin, BOOT button)
  final bool rtc; // usable by the ULP
  final int adc; // 1 = ADC1, 2 = ADC2 (shared with Wi-Fi), 0 = none
}

class PinUse {
  PinUse(this.gpio, this.fn, this.label);

  factory PinUse.fromJson(Map<String, dynamic> j) => PinUse(
    (j['gpio'] as num).toInt(),
    j['fn'] as String? ?? '',
    j['use'] as String? ?? '',
  );

  final int gpio;
  final String fn; // pressure, ch0, btn1, oled_sda, ...
  final String label;
}

class OledPins {
  OledPins({
    required this.enabled,
    required this.sda,
    required this.scl,
    required this.addr,
    required this.found,
  });

  factory OledPins.fromJson(Map<String, dynamic>? j) => OledPins(
    enabled: j?['enabled'] != false,
    sda: (j?['sda'] as num?)?.toInt() ?? 11,
    scl: (j?['scl'] as num?)?.toInt() ?? 12,
    addr: (j?['addr'] as num?)?.toInt() ?? 0x3C,
    found: j?['found'] == true,
  );

  final bool enabled;
  final int sda;
  final int scl;
  final int addr;
  final bool found;

  Map<String, dynamic> toArgs() => {
    'enabled': enabled,
    'sda': sda,
    'scl': scl,
    'addr': addr,
  };
}

/// Zap input button: a contact on a pin acting on a channel.
class ZapButton {
  ZapButton({
    required this.n,
    required this.used,
    required this.pin,
    required this.activeHigh,
    required this.pull,
    required this.action,
    required this.target,
    required this.minutes,
    this.pressed = false,
    this.presses = 0,
  });

  factory ZapButton.fromJson(Map<String, dynamic> j) => ZapButton(
    n: (j['n'] as num).toInt(),
    used: j['used'] == true,
    pin: (j['pin'] as num?)?.toInt() ?? 0,
    activeHigh: j['active_high'] == true,
    pull: j['pull'] as String? ?? 'up',
    action: j['action'] as String? ?? 'toggle',
    target: (j['target'] as num?)?.toInt() ?? 0,
    minutes: (j['minutes'] as num?)?.toInt() ?? 0,
    pressed: j['pressed'] == true,
    presses: (j['presses'] as num?)?.toInt() ?? 0,
  );

  final int n;
  final bool used;
  final int pin;
  final bool activeHigh;
  final String pull; // none | up | down
  final String action; // toggle | on | off | timer | all_off | screen
  final int target; // channel index
  final int minutes;
  final bool pressed;
  final int presses;

  ZapButton copyWith({
    bool? used,
    int? pin,
    bool? activeHigh,
    String? pull,
    String? action,
    int? target,
    int? minutes,
  }) => ZapButton(
    n: n,
    used: used ?? this.used,
    pin: pin ?? this.pin,
    activeHigh: activeHigh ?? this.activeHigh,
    pull: pull ?? this.pull,
    action: action ?? this.action,
    target: target ?? this.target,
    minutes: minutes ?? this.minutes,
  );

  Map<String, dynamic> toArgs() => {
    'n': n,
    'used': used,
    'pin': pin,
    'active_high': activeHigh,
    'pull': pull,
    'action': action,
    'target': target,
    'minutes': minutes,
  };

  static const actions = {
    'toggle': 'переключить канал',
    'on': 'включить канал',
    'off': 'выключить канал',
    'timer': 'таймер канала (повторно — отмена)',
    'all_off': 'выключить все каналы',
    'screen': 'только разбудить экран',
  };
  bool get needsChannel => action != 'all_off' && action != 'screen';
}

/// Pump function pins (ULP inputs/outputs + analog input).
class PumpPins {
  PumpPins({
    required this.pressure,
    required this.button,
    required this.pump,
    required this.state,
    required this.adc,
    required this.pressureHigh,
    required this.buttonHigh,
    required this.stateHigh,
    required this.pumpLow,
    required this.pullup,
    required this.pulldown,
  });

  factory PumpPins.fromJson(Map<String, dynamic> c) {
    Map<String, bool> flags(Object? o) => {
      for (final k in inputs) k: (o as Map?)?[k] == true,
    };
    return PumpPins(
      pressure: (c['pressure'] as num?)?.toInt() ?? 14,
      button: (c['button'] as num?)?.toInt() ?? 10,
      pump: (c['pump'] as num?)?.toInt() ?? 15,
      state: (c['state'] as num?)?.toInt() ?? 8,
      adc: (c['adc'] as num?)?.toInt() ?? 13,
      pressureHigh: c['pressure_active_high'] == true,
      buttonHigh: c['button_active_high'] == true,
      stateHigh: c['state_active_high'] == true,
      pumpLow: c['pump_active_low'] == true,
      pullup: flags(c['pullup']),
      pulldown: flags(c['pulldown']),
    );
  }

  static const inputs = ['pressure', 'button', 'state'];

  final int pressure, button, pump, state, adc; // 0 = not connected
  final bool pressureHigh, buttonHigh, stateHigh, pumpLow;
  final Map<String, bool> pullup, pulldown;

  int pinOf(String fn) => switch (fn) {
    'pressure' => pressure,
    'button' => button,
    'pump' => pump,
    'state' => state,
    'adc' => adc,
    _ => 0,
  };

  bool activeHigh(String fn) => switch (fn) {
    'pressure' => pressureHigh,
    'button' => buttonHigh,
    'state' => stateHigh,
    'pump' => !pumpLow,
    _ => true,
  };

  String pull(String fn) => pullup[fn] == true
      ? 'up'
      : pulldown[fn] == true
      ? 'down'
      : 'none';
}

class PinMap {
  PinMap({
    required this.board,
    required this.pins,
    required this.used,
    required this.roles,
    required this.config,
  });

  factory PinMap.fromJson(Map<String, dynamic> j) => PinMap(
    board: j['board'] as String? ?? '',
    pins: [
      for (final p in (j['pins'] as List? ?? const []))
        BoardPin.fromJson((p as Map).cast<String, dynamic>()),
    ],
    used: [
      for (final u in (j['used'] as List? ?? const []))
        PinUse.fromJson((u as Map).cast<String, dynamic>()),
    ],
    roles: {
      for (final e in ((j['roles'] as Map?) ?? const {}).entries)
        e.key as String: [
          for (final v in (e.value as List)) (v as num).toInt(),
        ],
    },
    config: ((j['config'] as Map?) ?? const {}).cast<String, dynamic>(),
  );

  final String board;
  final List<BoardPin> pins;
  final List<PinUse> used;
  final Map<String, List<int>> roles;
  final Map<String, dynamic> config;

  OledPins get oled =>
      OledPins.fromJson((config['oled'] as Map?)?.cast<String, dynamic>());
  PumpPins get pump => PumpPins.fromJson(config);
  List<ZapButton> get buttons => [
    for (final b in (config['buttons'] as List? ?? const []))
      ZapButton.fromJson((b as Map).cast<String, dynamic>()),
  ];

  List<PinUse> usesOf(int gpio) => [
    for (final u in used)
      if (u.gpio == gpio) u,
  ];
  BoardPin? pin(int gpio) {
    for (final p in pins) {
      if (p.gpio == gpio) return p;
    }
    return null;
  }

  /// Pins allowed for a role; falls back to all free header pins.
  List<int> role(String name) =>
      roles[name] ??
      [
        for (final p in pins)
          if (p.reserved == null) p.gpio,
      ];
}

// ------------------------------------------------------------------ Wi-Fi live

class InternetCheck {
  InternetCheck({
    required this.checked,
    required this.ok,
    required this.gateway,
    required this.dns,
    required this.latencyMs,
    required this.checkedAgoS,
    required this.downS,
    required this.checks,
    required this.fails,
  });

  factory InternetCheck.fromJson(Map<String, dynamic>? j) => InternetCheck(
    checked: j?['checked'] == true,
    ok: j?['ok'] == true,
    gateway: j?['gateway'] == true,
    dns: j?['dns'] == true,
    latencyMs: (j?['latency_ms'] as num?)?.toInt() ?? -1,
    checkedAgoS: (j?['checked_ago_s'] as num?)?.toInt() ?? -1,
    downS: (j?['down_s'] as num?)?.toInt() ?? 0,
    checks: (j?['checks'] as num?)?.toInt() ?? 0,
    fails: (j?['fails'] as num?)?.toInt() ?? 0,
  );

  final bool checked, ok, gateway, dns;
  final int latencyMs, checkedAgoS, downS, checks, fails;
}

class NetLive {
  NetLive({
    required this.connected,
    required this.ssid,
    required this.ip,
    required this.apActive,
    this.bssid,
    this.channel,
    this.rssi,
    this.quality,
    this.phy,
    this.gatewayIp,
    required this.history,
    this.rssiMin,
    this.rssiMax,
    this.rssiAvg,
    required this.sampleMs,
    required this.internet,
  });

  factory NetLive.fromJson(Map<String, dynamic> j) => NetLive(
    connected: j['connected'] == true,
    ssid: j['ssid'] as String? ?? '',
    ip: j['ip'] as String? ?? '',
    apActive: j['ap_active'] == true,
    bssid: j['bssid'] as String?,
    channel: (j['channel'] as num?)?.toInt(),
    rssi: (j['rssi'] as num?)?.toInt(),
    quality: (j['quality'] as num?)?.toInt(),
    phy: j['phy'] as String?,
    gatewayIp: j['gateway_ip'] as String?,
    history: [
      for (final v in (j['history'] as List? ?? const [])) (v as num).toInt(),
    ],
    rssiMin: (j['rssi_min'] as num?)?.toInt(),
    rssiMax: (j['rssi_max'] as num?)?.toInt(),
    rssiAvg: (j['rssi_avg'] as num?)?.toInt(),
    sampleMs: (j['sample_ms'] as num?)?.toInt() ?? 250,
    internet: InternetCheck.fromJson(
      (j['internet'] as Map?)?.cast<String, dynamic>(),
    ),
  );

  final bool connected;
  final String ssid, ip;
  final bool apActive;
  final String? bssid, phy, gatewayIp;
  final int? channel, rssi, quality, rssiMin, rssiMax, rssiAvg;
  final List<int> history; // dBm, oldest first; 0 = not connected
  final int sampleMs;
  final InternetCheck internet;
}

/// Plain words for a signal level (dBm), for placing the controller.
({String label, int bars}) signalWords(int? rssi) {
  if (rssi == null || rssi >= 0) return (label: 'нет сигнала', bars: 0);
  if (rssi >= -55) return (label: 'отличный', bars: 4);
  if (rssi >= -67) return (label: 'хороший', bars: 3);
  if (rssi >= -75) return (label: 'слабый, но рабочий', bars: 2);
  if (rssi >= -82) return (label: 'плохой: возможны обрывы', bars: 1);
  return (label: 'очень плохой', bars: 0);
}
