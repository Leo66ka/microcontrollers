// Modular firmware "rapture": the board's job comes from its preset
// (pins, signals with bindings, LED effects, images). See firmware cfg.h.
import 'dart:ui' show Color;

import 'hw_models.dart';

const raptureProject = 'rapture';

int _i(dynamic v) => v is num ? v.toInt() : 0;
double _d(dynamic v) => v is num ? v.toDouble() : 0;
String _s(dynamic v) => v is String ? v : '';

class RSignal {
  RSignal.fromJson(Map<String, dynamic> j)
    : id = _s(j['id']),
      name = _s(j['name']),
      icon = _s(j['icon']),
      unit = _s(j['unit']),
      isValue = j['kind'] == 'value',
      src = _s(j['src']),
      settable = j['settable'] == true,
      show = j['show'] != false,
      decimals = _i(j['decimals']),
      value = _d(j['value']),
      on = j['on'] == true;

  final String id, name, icon, unit, src;
  final bool isValue, settable, show, on;
  final int decimals;
  final double value;

  String get valueText => isValue
      ? '${value.toStringAsFixed(decimals.clamp(0, 4))}${unit.isEmpty ? '' : ' $unit'}'
      : (on ? 'вкл' : 'выкл');
}

class RPinState {
  RPinState.fromJson(Map<String, dynamic> j)
    : gpio = _i(j['gpio']),
      type = _s(j['type']),
      on = j['on'] == true,
      duty = j['duty'] is num ? _d(j['duty']) : null,
      color = j['color'] is String ? j['color'] as String : null,
      mv = j['mv'] is num ? _i(j['mv']) : null,
      value = j['value'] is num ? _d(j['value']) : null,
      ready = j['ready'] == true;

  final int gpio;
  final String type;
  final bool on, ready;
  final double? duty, value;
  final String? color;
  final int? mv;
}

class RaptureStatus {
  RaptureStatus.fromJson(Map<String, dynamic> j)
    : preset = _s(j['preset']),
      signals = [
        for (final s in (j['signals'] as List? ?? const []))
          if (s is Map) RSignal.fromJson(s.cast<String, dynamic>()),
      ],
      pins = [
        for (final p in (j['pins'] as List? ?? const []))
          if (p is Map) RPinState.fromJson(p.cast<String, dynamic>()),
      ],
      time = _i(j['time']),
      usb = _i(j['usb']),
      screenOn = j['screen_on'] == true,
      uptimeMs = _i(j['main_uptime_ms']);

  final String preset;
  final List<RSignal> signals;
  final List<RPinState> pins;
  final int time, usb, uptimeMs;
  final bool screenOn;

  int get onCount => signals.where((s) => !s.isValue && s.on).length;

  static bool looksLike(dynamic d) =>
      d is Map &&
      d['signals'] is List &&
      d['pins'] is List &&
      d.containsKey('preset');
}

/// What a strip shows right now (from led_frame).
class LedFrame {
  LedFrame.fromJson(Map<String, dynamic> j)
    : count = _i(j['count']),
      width = _i(j['width']),
      height = _i(j['height']),
      serpentine = j['serpentine'] == true,
      live = j['live'] == true,
      px = _parsePx(_s(j['px']));

  final int count, width, height;
  final bool serpentine, live;
  final List<Color> px;

  bool get isMatrix => width > 0 && height > 0;

  static List<Color> _parsePx(String hex) => [
    for (var i = 0; i + 6 <= hex.length; i += 6)
      Color(0xFF000000 | int.parse(hex.substring(i, i + 6), radix: 16)),
  ];

  /// LED index of matrix cell (x, y), top-left = 0.
  int index(int x, int y) =>
      y * width + ((serpentine && y.isOdd) ? width - 1 - x : x);
}

/// Board facts for the editor (get_hw): pins, what each can do, limits, effects.
class RaptureHw {
  RaptureHw.fromJson(Map<String, dynamic> j)
    : map = PinMap.fromJson(j),
      limits = (j['limits'] as Map? ?? const {}).cast<String, dynamic>(),
      effects = [
        for (final e in (j['effects'] as List? ?? const []))
          if (e is Map)
            (
              fx: _s(e['fx']),
              matrix: e['matrix'] == true,
              value: e['value'] == true,
            ),
      ];

  final PinMap map;
  final Map<String, dynamic> limits;
  final List<({String fx, bool matrix, bool value})> effects;

  List<int> role(String type) => map.role(type);
}

// ------------------------------------------------------------------ names for the UI

const pinTypes = <String, String>{
  'in': 'Вход (кнопка, датчик, контакт)',
  'out': 'Выход (затвор, реле, светодиод)',
  'pwm': 'ШИМ (яркость, скорость)',
  'rgb': 'RGB-светодиод (3 пина)',
  'adc': 'Аналоговый вход (напряжение)',
  'ws2812': 'Адресная лента / матрица WS2812B',
  'i2c': 'Экран I²C (SDA + SCL)',
  'uart': 'UART (TX + RX)',
};

int pinTypeGpios(String type) => switch (type) {
  'rgb' => 3,
  'i2c' || 'uart' => 2,
  _ => 1,
};

List<String> pinTypeParts(String type) => switch (type) {
  'rgb' => const ['R', 'G', 'B'],
  'i2c' => const ['SDA', 'SCL'],
  'uart' => const ['TX', 'RX'],
  _ => const [''],
};

bool pinTypeIsOutput(String t) =>
    t == 'out' || t == 'pwm' || t == 'rgb' || t == 'ws2812';

const fxNames = <String, String>{
  'none': 'Прозрачный (ничего)',
  'solid': 'Цвет',
  'blink': 'Мигание',
  'breathe': 'Дыхание',
  'rainbow': 'Радуга (вся)',
  'rainbow_cycle': 'Радуга бегущая',
  'chase': 'Бегущие огни',
  'comet': 'Комета',
  'scanner': 'Сканер туда-обратно',
  'sparkle': 'Искры',
  'twinkle': 'Мерцание звёзд',
  'fire': 'Огонь',
  'gradient': 'Градиент',
  'wipe': 'Заливка по очереди',
  'plasma': 'Плазма',
  'rain': 'Дождь / матрица',
  'bar': 'Шкала значения',
  'level_color': 'Цвет по значению',
  'text': 'Текст / цифры (матрица)',
  'image': 'Картинка / анимация',
};

const srcNames = <String, String>{
  'manual': 'Вручную (из приложения)',
  'pin': 'С входа или АЦП',
  'signal': 'Из другого сигнала',
  'module': 'Из модуля',
};

const opNames = <String, String>{
  'same': 'то же значение',
  'not': 'наоборот (НЕ)',
  'gt': 'больше порога',
  'lt': 'меньше порога',
  'scale': 'умножить на',
};
