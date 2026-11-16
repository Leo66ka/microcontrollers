/// Starting points for a board's preset (the editor's "Шаблон" menu).
/// The onboard LED differs: S2 Mini has a blue LED on GPIO15, S3 Mini a WS2812
/// on GPIO47, C3 Super Mini a blue LED on GPIO8 (lit at low), C6 Super Mini a
/// WS2812 on GPIO8.
Map<String, Map<String, dynamic>> presetTemplates(String chip) {
  final t = _templates(chip);
  final map = _pinMap[chip];
  if (map == null) return t;
  // C3 / C6: other free pins (11-17 are flash / USB / console there)
  Object? remap(Object? v, [String? key]) {
    if (v is Map) {
      return {
        for (final e in v.entries) e.key: remap(e.value, e.key as String),
      };
    }
    if (v is List) return [for (final x in v) remap(x, key)];
    if (v is int && (key == 'gpio' || key == 'pin')) return map[v] ?? v;
    return v;
  }

  return {
    for (final e in t.entries) e.key: remap(e.value) as Map<String, dynamic>,
  };
}

/// S2 / S3 template pin -> C3 / C6 pin: screen SDA/SCL 6/7, strip 10 / 18,
/// button = the BOOT button (GPIO9), outputs 3/4 or 2/3.
const _pinMap = {
  'esp32c3': {11: 6, 12: 7, 18: 10, 0: 9, 16: 3, 17: 4},
  'esp32c6': {11: 6, 12: 7, 0: 9, 16: 2, 17: 3},
};

Map<String, Map<String, dynamic>> _templates(String chip) {
  final s3 = chip.startsWith('esp32s3') || chip == 'esp32c6'; // onboard WS2812
  final ledG = switch (chip) {
    'esp32s3_n16r8' => 48, // DevKitC-1 N16R8
    'esp32s3' => 47,
    'esp32c3' || 'esp32c6' => 8,
    _ => 15,
  };
  final screen = {
    'type': 'i2c',
    'gpio': [11, 12],
    'label': 'Экран',
    'device': 'ssd1306',
    'addr': 60,
  };
  final boardLed = s3
      ? {
          'type': 'ws2812',
          'gpio': ledG,
          'label': 'RGB на плате',
          'count': 1,
          'brightness': 30,
        }
      : {
          'type': 'out',
          'gpio': ledG,
          'label': 'Светодиод на плате',
          if (chip == 'esp32c3') 'active_low': true,
        };
  final ledBind = s3
      ? {
          'pin': ledG,
          'fx': {'fx': 'solid', 'color': '#00a0ff'},
        }
      : {'pin': ledG};
  return {
    'Пусто': {
      'name': 'Пусто',
      'pins': [screen, boardLed],
      'signals': [
        {
          'id': 'led',
          'name': 'Светодиод',
          'icon': 'lightbulb',
          'kind': 'bool',
          'src': {'type': 'manual'},
          'bind': [ledBind],
        },
      ],
    },
    'Матрица 8×8 + батарея': {
      'name': 'Матрица',
      'pins': [
        screen,
        {
          'type': 'ws2812',
          'gpio': 18,
          'label': 'Матрица',
          'count': 64,
          'width': 8,
          'height': 8,
          'serpentine': true,
          'brightness': 25,
          'fx': {'fx': 'plasma', 'speed': 60, 'brightness': 120},
        },
        {
          'type': 'adc',
          'gpio': 1,
          'label': 'Батарея',
          'mul': 2.0,
          'unit': 'В',
          'decimals': 2,
        },
      ],
      'signals': [
        {
          'id': 'bat',
          'name': 'Батарея',
          'icon': 'battery_full',
          'kind': 'value',
          'unit': 'В',
          'src': {'type': 'pin', 'pin': 1},
          'bind': [
            {
              'pin': 18,
              'seg': [56, 8],
              'min': 3.3,
              'max': 4.2,
              'fx': {'fx': 'bar', 'color': '#ff2000', 'color2': '#00ff40'},
            },
          ],
        },
        {
          'id': 'bat_low',
          'name': 'Разряжена',
          'icon': 'battery_alert',
          'kind': 'bool',
          'src': {
            'type': 'signal',
            'signal': 'bat',
            'op': 'lt',
            'value': 3.4,
            'hyst': 0.1,
          },
          'bind': [
            {
              'pin': 18,
              'seg': [0, 56],
              'fx': {
                'fx': 'blink',
                'color': '#ff0000',
                'speed': 90,
                'brightness': 160,
              },
            },
          ],
        },
        {
          'id': 'msg',
          'name': 'Бегущая строка',
          'icon': 'tv',
          'kind': 'bool',
          'src': {'type': 'manual'},
          'bind': [
            {
              'pin': 18,
              'fx': {
                'fx': 'text',
                'text': 'Привет!',
                'color': '#ffd000',
                'speed': 140,
              },
            },
          ],
        },
      ],
    },
    'Лента + кнопка': {
      'name': 'Лента',
      'pins': [
        screen,
        {
          'type': 'ws2812',
          'gpio': 18,
          'label': 'Лента',
          'count': 30,
          'brightness': 40,
        },
        {
          'type': 'in',
          'gpio': 0,
          'label': 'Кнопка BOOT',
          'pull': 'up',
          'active_low': true,
        },
      ],
      'signals': [
        {
          'id': 'btn',
          'name': 'Кнопка',
          'icon': 'touch_app',
          'kind': 'bool',
          'src': {'type': 'pin', 'pin': 0},
          'bind': [
            {
              'pin': 18,
              'fx': {'fx': 'rainbow_cycle', 'speed': 200},
            },
          ],
        },
        {
          'id': 'night',
          'name': 'Ночник',
          'icon': 'light',
          'kind': 'bool',
          'src': {'type': 'manual'},
          'bind': [
            {
              'pin': 18,
              'fx': {'fx': 'breathe', 'color': '#ff8020', 'speed': 40},
            },
          ],
        },
      ],
    },
    'Затвор + светодиод + реле': {
      'name': 'Нагрузка',
      'pins': [
        screen,
        boardLed,
        {'type': 'out', 'gpio': 16, 'label': 'Затвор MOSFET'},
        {'type': 'out', 'gpio': 17, 'label': 'Реле', 'active_low': true},
        {'type': 'adc', 'gpio': 1, 'label': 'Батарея', 'mul': 2.0, 'unit': 'В'},
      ],
      'signals': [
        {
          'id': 'load',
          'name': 'Нагрузка',
          'icon': 'power',
          'kind': 'bool',
          'src': {'type': 'manual'},
          'bind': [
            {'pin': 16},
            {'pin': 17},
            s3
                ? {
                    'pin': ledG,
                    'fx': {'fx': 'solid', 'color': '#00ff40'},
                  }
                : {'pin': ledG},
          ],
        },
        {
          'id': 'bat',
          'name': 'Батарея',
          'icon': 'battery_full',
          'kind': 'value',
          'unit': 'В',
          'src': {'type': 'pin', 'pin': 1},
        },
      ],
    },
  };
}
