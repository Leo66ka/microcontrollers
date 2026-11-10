/// Data of the zap_wizzarding program (power channels, solar / battery).
library;

int _i(dynamic v) => v is num ? v.toInt() : 0;
bool _b(dynamic v) => v == true;
String _s(dynamic v) => v is String ? v : '';
Map<String, dynamic> _m(dynamic v) =>
    v is Map ? v.cast<String, dynamic>() : const {};

const zapProject = 'zap_wizzarding';

enum ZapPriority { low, high, absolute }

ZapPriority _prio(String s) => switch (s) {
  'high' => ZapPriority.high,
  'absolute' => ZapPriority.absolute,
  _ => ZapPriority.low,
};

String priorityText(ZapPriority p) => switch (p) {
  ZapPriority.low => 'низкий',
  ZapPriority.high => 'высокий',
  ZapPriority.absolute => 'абсолютный',
};

String priorityHint(ZapPriority p) => switch (p) {
  ZapPriority.low => 'отключается первым при просадке напряжения',
  ZapPriority.high => 'отключается только при сильной просадке',
  ZapPriority.absolute => 'никогда не отключается автоматически',
};

class ZapChannel {
  ZapChannel.fromJson(Map<String, dynamic> j)
    : id = _i(j['id']),
      name = _s(j['name']),
      pin = _i(j['pin']),
      activeLow = _b(j['active_low']),
      priority = _prio(_s(j['priority'])),
      schedEnabled = _b(_m(j['schedule'])['enabled']),
      schedOn = _s(_m(j['schedule'])['on']),
      schedOff = _s(_m(j['schedule'])['off']),
      on = _b(j['on']),
      requested = _b(j['requested']),
      manual = _b(j['manual']),
      source = _s(j['source']),
      timerLeftMs = _i(j['timer_left_ms']),
      shed = _b(j['shed']);

  final int id;
  final String name;
  final int pin;
  final bool activeLow;
  final ZapPriority priority;
  final bool schedEnabled;
  final String schedOn; // "HH:MM"
  final String schedOff;

  // status only
  final bool on;
  final bool requested;
  final bool manual;
  final String source; // manual / timer / schedule / override
  final int timerLeftMs;
  final bool shed;
}

String sourceText(String s) => switch (s) {
  'timer' => 'по таймеру',
  'schedule' => 'по расписанию',
  'override' => 'вручную (расписание ждёт)',
  _ => 'вручную',
};

class ZapStatus {
  ZapStatus.fromJson(Map<String, dynamic> j)
    : raw = j,
      mv = (_m(j['power'])['mv'] as num?)?.toInt() ?? -1,
      shed = _s(_m(j['power'])['shed']),
      adcPin = _i(_m(j['power'])['adc_pin']),
      voltSrc = _s(_m(j['power'])['volt_src']),
      channels = [
        for (final c in (j['channels'] as List? ?? const []))
          if (c is Map) ZapChannel.fromJson(c.cast<String, dynamic>()),
      ],
      time = _i(j['time']),
      usb = _i(j['usb']),
      screenOn = _b(j['screen_on']),
      mainUptimeMs = _i(j['main_uptime_ms']),
      inverter = j['inverter'] is Map
          ? InverterStatus.fromJson(_m(j['inverter']))
          : null;

  final Map<String, dynamic> raw;
  final int mv; // -1 = no measurement
  final String shed; // none / low / high
  final int adcPin;
  final String voltSrc; // adc / inverter
  final List<ZapChannel> channels;
  final int time;
  final int usb;
  final bool screenOn;
  final int mainUptimeMs;
  final InverterStatus? inverter;

  int get onCount => channels.where((c) => c.on).length;

  bool get hasSensor => voltSrc == 'inverter' || adcPin > 0;

  static bool looksLike(dynamic d) =>
      d is Map &&
      d['power'] is Map &&
      d['channels'] is List &&
      d.containsKey('main_uptime_ms');
}

String shedText(String s) => switch (s) {
  'low' => 'Просадка: отключены нагрузки с низким приоритетом',
  'high' => 'Сильная просадка: отключены низкий и высокий приоритеты',
  _ => 'Напряжение в норме: все нагрузки разрешены',
};

class ZapPower {
  ZapPower({
    required this.adcPin,
    required this.divider,
    required this.lowMv,
    required this.highMv,
    required this.hystMv,
    required this.delayMs,
    this.voltSrc = 'adc',
  });

  ZapPower.fromJson(Map<String, dynamic> j)
    : adcPin = _i(j['adc_pin']),
      divider = (j['divider'] as num?)?.toDouble() ?? 11,
      lowMv = _i(j['low_mv']),
      highMv = _i(j['high_mv']),
      hystMv = _i(j['hyst_mv']),
      delayMs = _i(j['delay_ms']),
      voltSrc = _s(j['volt_src']).isEmpty ? 'adc' : _s(j['volt_src']);

  final int adcPin; // 0 = no measurement
  final double divider; // V = V_adc * divider
  final int lowMv; // below: low priority off (0 = off)
  final int highMv; // below: high priority off too (0 = off)
  final int hystMv;
  final int delayMs;

  /// 'adc' = ADC pin, 'inverter' = battery voltage reported by the inverter.
  final String voltSrc;

  Map<String, dynamic> toArgs() => {
    'adc_pin': adcPin,
    'divider': divider,
    'low_mv': lowMv,
    'high_mv': highMv,
    'hyst_mv': hystMv,
    'delay_ms': delayMs,
    'volt_src': voltSrc,
  };
}

class ZapConfig {
  ZapConfig.fromJson(Map<String, dynamic> j)
    : channels = [
        for (final c in (j['channels'] as List? ?? const []))
          if (c is Map) ZapChannel.fromJson(c.cast<String, dynamic>()),
      ],
      power = ZapPower.fromJson(_m(j['power'])),
      allowedPins = [
        for (final p in (j['allowed_pins'] as List? ?? const [])) _i(p),
      ],
      adcPins = [for (final p in (j['adc_pins'] as List? ?? const [])) _i(p)],
      maxChannels = _i(j['max_channels']),
      inverter = InverterConfig.fromJson(_m(j['inverter']));

  final List<ZapChannel> channels;
  final ZapPower power;
  final List<int> allowedPins;
  final List<int> adcPins;
  final int maxChannels;
  final InverterConfig inverter;

  static bool looksLike(dynamic d) => d is Map && d.containsKey('allowed_pins');
}

// ------------------------------------------------------------------ inverter (PI18 over the COM port)

double _d(dynamic v) => v is num ? v.toDouble() : 0;

class InverterData {
  InverterData.fromJson(Map<String, dynamic> j)
    : raw = j,
      gridV = _d(j['grid_v']),
      gridHz = _d(j['grid_hz']),
      outV = _d(j['out_v']),
      outHz = _d(j['out_hz']),
      outVa = _i(j['out_va']),
      outW = _i(j['out_w']),
      loadPct = _i(j['load_pct']),
      batV = _d(j['bat_v']),
      batChgA = _i(j['bat_chg_a']),
      batDisA = _i(j['bat_dis_a']),
      batCap = _i(j['bat_cap']),
      tempInv = _i(j['temp_inv']),
      tempMppt1 = _i(j['temp_mppt1']),
      tempMppt2 = _i(j['temp_mppt2']),
      pv1W = _i(j['pv1_w']),
      pv2W = _i(j['pv2_w']),
      pv1V = _d(j['pv1_v']),
      pv2V = _d(j['pv2_v']),
      pvW = _i(j['pv_w']),
      mppt1 = _i(j['mppt1']),
      mppt2 = _i(j['mppt2']),
      loadOn = _i(j['load_on']) == 1,
      batDir = _i(j['bat_dir']),
      dcacDir = _i(j['dcac_dir']),
      lineDir = _i(j['line_dir']),
      workMode = (j['work_mode'] as num?)?.toInt() ?? -1,
      gridFlow =
          j['grid_flow'] as String? ??
          (_i(j['line_dir']) == 1 ? 'import' : 'none');

  /// All fields as sent (for the simulator editor's live hints).
  final Map<String, dynamic> raw;

  /// import = taking from the grid, export = giving to the grid, none.
  final String gridFlow;

  final double gridV, gridHz, outV, outHz, batV, pv1V, pv2V;
  final int outVa,
      outW,
      loadPct,
      batChgA,
      batDisA,
      batCap,
      tempInv,
      tempMppt1,
      tempMppt2;
  final int pv1W, pv2W, pvW, mppt1, mppt2, batDir, dcacDir, lineDir, workMode;
  final bool loadOn;

  bool get hasGrid => gridV > 50;
}

String inverterModeText(int m) => switch (m) {
  0 => 'включение',
  1 => 'ожидание',
  2 => 'от сети (байпас)',
  3 => 'от батареи',
  4 => 'АВАРИЯ',
  5 => 'гибридный (солнце + сеть)',
  _ => '—',
};

String mpptText(int s) => switch (s) {
  2 => 'заряжает',
  1 => 'норма, не заряжает',
  0 => 'нет / ошибка',
  _ => '—',
};

class InverterStatus {
  InverterStatus.fromJson(Map<String, dynamic> j)
    : mode = _s(j['mode']),
      ok = _b(j['ok']),
      ageMs = _i(j['age_ms']),
      frames = _i(j['frames']),
      crcErrors = _i(j['crc_errors']),
      badFrames = _i(j['bad_frames']),
      lastRaw = _s(j['last_raw']),
      feedGrid = j['feed_grid'] != false,
      link = j['link'] is Map ? InverterLink.fromJson(_m(j['link'])) : null,
      data = j['data'] is Map ? InverterData.fromJson(_m(j['data'])) : null;

  final String mode; // off / uart / sim
  final bool ok;
  final int ageMs;
  final int frames, crcErrors, badFrames;
  final String lastRaw;
  final bool feedGrid;

  /// COM-port diagnostics (firmware 1.0.2+, only in the uart mode).
  final InverterLink? link;
  final InverterData? data;
}

/// What the COM port sees: one-word state and the counters behind it.
class InverterLink {
  InverterLink.fromJson(Map<String, dynamic> j)
    : state = _s(j['state']),
      protocol = (j['protocol'] as num?)?.toInt() ?? -1,
      queries = _i(j['queries']),
      noReply = _i(j['no_reply']),
      rxBytes = _i(j['rx_bytes']),
      otherProtocol = _i(j['other_protocol']),
      nak = _i(j['nak']),
      otherFrames = _i(j['other_frames']),
      lastRxHex = _s(j['last_rx_hex']);

  final String state;
  final int protocol,
      queries,
      noReply,
      rxBytes,
      otherProtocol,
      nak,
      otherFrames;
  final String lastRxHex;

  bool get good => state == 'ok';

  /// Short state for the card header.
  String get title => switch (state) {
    'ok' => 'связь есть',
    'starting' => 'подключение…',
    'waiting' => 'слушаем, данных пока нет',
    'silent' => 'инвертор молчит',
    'garbage' => 'приходит мусор',
    'crc' => 'ошибки CRC',
    'nak' => 'инвертор отклоняет запросы',
    'other_protocol' => 'другой протокол (PI30)',
    'stale' => 'ответы пропали',
    _ => state,
  };

  /// What to check, in plain words.
  String get hint => switch (state) {
    'silent' =>
      'От инвертора не пришло ни одного байта. Проверьте: TX и RX не перепутаны '
          '(TX платы → RX инвертора), общий GND, питание MAX3232 (3,3 В), '
          'кабель вставлен в порт RS232, а не в порт BMS или параллели.',
    'garbage' =>
      'Байты приходят, но это не кадры PI18. Обычно это значит: нет преобразователя уровня '
          '(RS232 напрямую на GPIO нельзя: ±12 В), или перепутаны пины разъёма, или к порту '
          'подключено что-то другое (Wi-Fi-модуль инвертора, BMS).',
    'crc' =>
      'Кадры приходят, но контрольная сумма не сходится: помехи или плохой контакт. '
          'Укоротите кабель, проверьте GND. Можно временно отключить проверку CRC.',
    'nak' => 'Инвертор отвечает «^0»: команда не понята. Возможно, это другая версия протокола.',
    'other_protocol' =>
      'Инвертор отвечает в формате «(…» — это протокол PI30 (команды QPIGS), а не PI18. '
          'Этот инвертор пока не поддерживается.',
    'stale' => 'Раньше инвертор отвечал, а сейчас перестал. Проверьте кабель и питание инвертора.',
    'waiting' =>
      'Режим «только слушать»: ждём, когда другое устройство опросит инвертор.',
    _ => '',
  };
}

class InverterConfig {
  InverterConfig({
    required this.mode,
    required this.txPin,
    required this.rxPin,
    required this.poll,
    required this.intervalMs,
    required this.checkCrc,
    this.feedGrid = true,
    this.ratedVa = 5000,
    this.sim = const {},
    this.uartPins = const [],
  });

  InverterConfig.fromJson(Map<String, dynamic> j)
    : mode = _s(j['mode']).isEmpty ? 'off' : _s(j['mode']),
      txPin = _i(j['tx_pin']),
      rxPin = _i(j['rx_pin']),
      poll = j['poll'] != false,
      intervalMs = _i(j['interval_ms']),
      checkCrc = j['check_crc'] != false,
      feedGrid = j['feed_grid'] != false,
      ratedVa = j['rated_va'] is num ? (j['rated_va'] as num).toInt() : 5000,
      sim = j['sim'] is Map
          ? (j['sim'] as Map).cast<String, dynamic>()
          : const {},
      uartPins = [for (final p in (j['uart_pins'] as List? ?? const [])) _i(p)];

  final String mode;
  final int txPin, rxPin;
  final bool poll;
  final int intervalMs;
  final bool checkCrc;

  /// Hybrid: surplus solar goes to the grid; off = off-grid.
  final bool feedGrid;
  final int ratedVa;

  /// Simulator values set by hand (key -> number / bool); null = automatic.
  final Map<String, dynamic> sim;
  final List<int> uartPins;

  Map<String, dynamic> toArgs() => {
    'mode': mode,
    'tx_pin': txPin,
    'rx_pin': rxPin,
    'poll': poll,
    'interval_ms': intervalMs,
    'check_crc': checkCrc,
    'feed_grid': feedGrid,
    'rated_va': ratedVa,
  };
}
