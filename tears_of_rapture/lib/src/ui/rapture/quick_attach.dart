import 'package:flutter/material.dart';

import '../../rapture_models.dart';
import 'icons.dart';

/// Simple attachments that are just a pin + a signal (no module needed):
/// picked from a list with what they are for and how to wire them.
class Attachment {
  const Attachment({
    required this.name,
    required this.icon,
    required this.group,
    required this.desc,
    required this.wiring,
    required this.role,
    required this.pin,
    required this.signal,
  });

  final String name, icon, group, desc, wiring;
  final String role; // GPIO role from get_hw: in / out / pwm / adc / ws2812
  final Map<String, dynamic> pin; // without gpio
  final Map<String, dynamic> signal; // without id; src pin / bind filled in

  bool get isOutput => const {'out', 'pwm', 'ws2812'}.contains(pin['type']);
}

const attachments = <Attachment>[
  // ---- outputs
  Attachment(
    name: 'Реле / контактор',
    icon: 'power',
    group: 'Выходы',
    desc: 'Включает нагрузку 220 В: насос, бойлер, свет. Модули реле с оптроном обычно включаются нулём.',
    wiring: 'IN → пин, VCC → 5 В (или 3,3 В), GND → GND. Нагрузку — через контакты COM/NO.',
    role: 'out',
    pin: {'type': 'out', 'label': 'Реле', 'active_low': true},
    signal: {
      'name': 'Реле',
      'icon': 'power',
      'kind': 'bool',
      'src': {'type': 'manual'},
    },
  ),
  Attachment(
    name: 'Светодиод',
    icon: 'lightbulb',
    group: 'Выходы',
    desc: 'Индикатор: вкл/выкл, мигание, дыхание.',
    wiring: 'Пин → резистор 220–470 Ом → анод (+), катод → GND.',
    role: 'out',
    pin: {'type': 'out', 'label': 'Светодиод'},
    signal: {
      'name': 'Светодиод',
      'icon': 'lightbulb',
      'kind': 'bool',
      'src': {'type': 'manual'},
    },
  ),
  Attachment(
    name: 'MOSFET / диммер ленты 12 В',
    icon: 'tune',
    group: 'Выходы',
    desc: 'Плавная яркость светодиодной ленты, скорость мотора постоянного тока, мощность тэна — ШИМ 0…100 %.',
    wiring: 'Модуль MOSFET (IRF520 / AOD4184 / D4184): SIG → пин, GND общий. Нагрузка между V+ и выходом модуля.',
    role: 'pwm',
    pin: {'type': 'pwm', 'label': 'MOSFET', 'freq': 1000},
    signal: {
      'name': 'Мощность',
      'icon': 'tune',
      'kind': 'value',
      'unit': '%',
      'decimals': 0,
      'src': {'type': 'manual'},
    },
  ),
  Attachment(
    name: 'Вентилятор 4-pin (ШИМ)',
    icon: 'air',
    group: 'Выходы',
    desc: 'Компьютерный вентилятор 12 В с ШИМ-входом: скорость 0…100 %.',
    wiring: 'Синий провод (PWM) → пин, чёрный → GND (общий с платой), жёлтый/красный — к 12 В.',
    role: 'pwm',
    pin: {'type': 'pwm', 'label': 'Вентилятор', 'freq': 25000},
    signal: {
      'name': 'Вентилятор',
      'icon': 'air',
      'kind': 'value',
      'unit': '%',
      'decimals': 0,
      'src': {'type': 'manual'},
    },
  ),
  Attachment(
    name: 'Адресная лента WS2812B (30 шт)',
    icon: 'grid_on',
    group: 'Выходы',
    desc: 'Каждый светодиод своего цвета: эффекты, шкалы значений, текст на матрице. Число светодиодов поменяйте в пине.',
    wiring: 'DIN → пин (лучше через резистор 330 Ом), +5 В от своего блока (60 мА на светодиод при белом), GND общий.',
    role: 'ws2812',
    pin: {'type': 'ws2812', 'label': 'Лента', 'count': 30, 'brightness': 40},
    signal: {
      'name': 'Лента',
      'icon': 'lightbulb',
      'kind': 'bool',
      'src': {'type': 'manual'},
    },
  ),
  // ---- inputs
  Attachment(
    name: 'Кнопка',
    icon: 'touch_app',
    group: 'Входы',
    desc: 'Обычная кнопка. Клики, двойные и долгие — добавьте модуль «Умная кнопка» на этот сигнал.',
    wiring: 'Между пином и GND (подтяжка внутри).',
    role: 'in',
    pin: {
      'type': 'in',
      'label': 'Кнопка',
      'pull': 'up',
      'active_low': true,
      'debounce_ms': 30,
    },
    signal: {'name': 'Кнопка', 'icon': 'touch_app', 'kind': 'bool'},
  ),
  Attachment(
    name: 'Геркон / концевик / дверь',
    icon: 'door_front',
    group: 'Входы',
    desc: 'Магнитный датчик двери или окна, концевой выключатель, поплавок. «Вкл» = замкнут.',
    wiring: 'Между пином и GND.',
    role: 'in',
    pin: {
      'type': 'in',
      'label': 'Геркон',
      'pull': 'up',
      'active_low': true,
      'debounce_ms': 50,
    },
    signal: {'name': 'Дверь закрыта', 'icon': 'door_front', 'kind': 'bool'},
  ),
  Attachment(
    name: 'Датчик движения PIR (HC-SR501)',
    icon: 'motion',
    group: 'Входы',
    desc: 'Есть ли кто-то рядом (до 7 м). Время удержания и чувствительность — винтами на датчике.',
    wiring: 'VCC → 5 В, OUT → пин (у датчика выход 3,3 В), GND → GND.',
    role: 'in',
    pin: {
      'type': 'in',
      'label': 'PIR',
      'pull': 'down',
      'active_low': false,
      'debounce_ms': 0,
    },
    signal: {'name': 'Движение', 'icon': 'motion', 'kind': 'bool'},
  ),
  Attachment(
    name: 'Протечка воды (цифровой)',
    icon: 'water_damage',
    group: 'Входы',
    desc: 'Модуль с компаратором: вода на контактах — «вкл». Дешёвая защита от потопа.',
    wiring:
        'VCC → 3,3 В, GND → GND, DO → пин. Порог — подстроечником на модуле.',
    role: 'in',
    pin: {
      'type': 'in',
      'label': 'Протечка',
      'pull': 'up',
      'active_low': true,
      'debounce_ms': 200,
    },
    signal: {'name': 'Протечка', 'icon': 'water_damage', 'kind': 'bool'},
  ),
  Attachment(
    name: 'Датчик пламени / звука / наклона',
    icon: 'flare',
    group: 'Входы',
    desc: 'Модули с выходом DO: сработал — «вкл».',
    wiring: 'VCC → 3,3 В, GND → GND, DO → пин.',
    role: 'in',
    pin: {
      'type': 'in',
      'label': 'Датчик',
      'pull': 'up',
      'active_low': true,
      'debounce_ms': 20,
    },
    signal: {'name': 'Сработал', 'icon': 'warning', 'kind': 'bool'},
  ),
  // ---- analog
  Attachment(
    name: 'Фоторезистор (освещённость)',
    icon: 'wb_sunny',
    group: 'Аналоговые',
    desc: 'Светло или темно: вечерний свет, ночник. Значение растёт с темнотой (модуль) — порог задайте сигналом «больше/меньше».',
    wiring: 'Модуль: AO → пин, VCC → 3,3 В. Или фоторезистор от 3,3 В к пину + 10 кОм от пина к GND.',
    role: 'adc',
    pin: {
      'type': 'adc',
      'label': 'Фоторезистор',
      'mul': 30.3,
      'unit': '%',
      'decimals': 0,
    },
    signal: {
      'name': 'Освещённость',
      'icon': 'wb_sunny',
      'kind': 'value',
      'unit': '%',
      'decimals': 0,
    },
  ),
  Attachment(
    name: 'Влажность почвы (ёмкостный)',
    icon: 'grass',
    group: 'Аналоговые',
    desc: 'Сухо или мокро для автополива. Чем влажнее, тем ниже напряжение: откалибруйте модулем «Вычисление» (пересчёт шкалы).',
    wiring: 'AOUT → пин, VCC → 3,3 В, GND → GND.',
    role: 'adc',
    pin: {
      'type': 'adc',
      'label': 'Почва',
      'mul': 1,
      'unit': 'В',
      'decimals': 2,
    },
    signal: {
      'name': 'Почва',
      'icon': 'grass',
      'kind': 'value',
      'unit': 'В',
      'decimals': 2,
    },
  ),
  Attachment(
    name: 'Потенциометр (ручка 0…100 %)',
    icon: 'tune',
    group: 'Аналоговые',
    desc: 'Плавная ручка: уставка, яркость, скорость.',
    wiring: 'Крайние выводы → 3,3 В и GND, средний → пин.',
    role: 'adc',
    pin: {
      'type': 'adc',
      'label': 'Ручка',
      'mul': 30.3,
      'unit': '%',
      'decimals': 0,
    },
    signal: {
      'name': 'Ручка',
      'icon': 'tune',
      'kind': 'value',
      'unit': '%',
      'decimals': 0,
    },
  ),
  Attachment(
    name: 'Напряжение батареи 12 В',
    icon: 'battery_full',
    group: 'Аналоговые',
    desc: 'Аккумулятор до ~25 В через делитель 100 кОм / 10 кОм (×11). Для 5 В — делитель 1:1 (×2).',
    wiring: '+ батареи → 100 кОм → пин → 10 кОм → GND. Минус батареи — к GND платы.',
    role: 'adc',
    pin: {
      'type': 'adc',
      'label': 'Батарея',
      'mul': 11,
      'unit': 'В',
      'decimals': 2,
    },
    signal: {
      'name': 'Батарея',
      'icon': 'battery_full',
      'kind': 'value',
      'unit': 'В',
      'decimals': 2,
    },
  ),
  Attachment(
    name: 'Датчик давления 0,5–4,5 В',
    icon: 'compress',
    group: 'Аналоговые',
    desc: 'Давление в системе водоснабжения, 0…12 бар. Выход 5-вольтовый — через делитель 1:1; в барах — модулем «Вычисление» (0,25…2,25 В → 0…12).',
    wiring:
        'Красный → 5 В, чёрный → GND, жёлтый → делитель 10 кОм/10 кОм → пин.',
    role: 'adc',
    pin: {
      'type': 'adc',
      'label': 'Давление',
      'mul': 2,
      'unit': 'В',
      'decimals': 2,
    },
    signal: {
      'name': 'Давление (В)',
      'icon': 'compress',
      'kind': 'value',
      'unit': 'В',
      'decimals': 2,
    },
  ),
];

/// Choose an attachment and its GPIO; returns (pin, signal) for the preset.
Future<({Map<String, dynamic> pin, Map<String, dynamic> signal})?>
pickAttachment(
  BuildContext context, {
  required RaptureHw? hw,
  required Map<int, String> used,
  required Set<String> takenIds,
}) async {
  final a = await showDialog<Attachment>(
    context: context,
    builder: (_) => const _AttachList(),
  );
  if (a == null || !context.mounted) return null;
  final gpio = await showDialog<int>(
    context: context,
    builder: (_) => _GpioPick(a: a, hw: hw, used: used),
  );
  if (gpio == null) return null;
  var base = (a.pin['label'] as String).toLowerCase().replaceAll(
    RegExp(r'[^a-z0-9]'),
    '',
  );
  if (base.isEmpty) base = a.pin['type'] as String;
  var id = base, n = 2;
  while (takenIds.contains(id)) {
    id = '$base${n++}';
  }
  final pin = {...a.pin, 'gpio': gpio};
  final sig = <String, dynamic>{...a.signal, 'id': id};
  if (a.isOutput) {
    sig['bind'] = [
      {
        'pin': gpio,
        if (a.pin['type'] == 'pwm') ...{'min': 0, 'max': 100},
        if (a.pin['type'] == 'ws2812') 'fx': {'fx': 'rainbow_cycle'},
      },
    ];
    sig['src'] ??= {'type': 'manual'};
  } else {
    sig['src'] = {'type': 'pin', 'pin': gpio};
    sig['bind'] = <dynamic>[];
  }
  return (pin: pin, signal: sig);
}

class _AttachList extends StatelessWidget {
  const _AttachList();

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final groups = <String, List<Attachment>>{};
    for (final a in attachments) {
      (groups[a.group] ??= []).add(a);
    }
    return AlertDialog(
      title: const Text('Подключить навес'),
      content: SizedBox(
        width: 540,
        height: 520,
        child: ListView(
          children: [
            Text(
              'Простые вещи на одном пине. Датчики с протоколом (DS18B20, DHT, BME280), моторы, '
              'пульты, клавиатуры — в разделе «Модули».',
              style: t.textTheme.bodySmall,
            ),
            for (final g in groups.entries) ...[
              Padding(
                padding: const EdgeInsets.only(top: 12, bottom: 4),
                child: Text(
                  g.key,
                  style: t.textTheme.titleSmall?.copyWith(
                    color: t.colorScheme.primary,
                  ),
                ),
              ),
              for (final a in g.value)
                ListTile(
                  dense: true,
                  contentPadding: EdgeInsets.zero,
                  leading: Icon(iconFor(a.icon)),
                  title: Text(a.name),
                  subtitle: Text(
                    a.desc,
                    maxLines: 2,
                    overflow: TextOverflow.ellipsis,
                  ),
                  onTap: () => Navigator.pop(context, a),
                ),
            ],
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Отмена'),
        ),
      ],
    );
  }
}

class _GpioPick extends StatefulWidget {
  const _GpioPick({required this.a, required this.hw, required this.used});
  final Attachment a;
  final RaptureHw? hw;
  final Map<int, String> used;

  @override
  State<_GpioPick> createState() => _GpioPickState();
}

class _GpioPickState extends State<_GpioPick> {
  int? _g;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final role =
        widget.hw?.role(widget.a.role == 'adc' ? 'adc' : widget.a.role) ??
        [for (var i = 1; i <= 21; i++) i];
    return AlertDialog(
      title: Text(widget.a.name),
      content: SizedBox(
        width: 440,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(widget.a.desc, style: t.textTheme.bodySmall),
            const SizedBox(height: 8),
            Text('Подключение', style: t.textTheme.labelMedium),
            Text(widget.a.wiring, style: t.textTheme.bodySmall),
            const SizedBox(height: 12),
            DropdownButtonFormField<int>(
              initialValue: _g,
              isExpanded: true,
              decoration: const InputDecoration(
                labelText: 'Пин',
                isDense: true,
              ),
              items: [
                for (final g in role)
                  DropdownMenuItem(
                    value: g,
                    enabled: !widget.used.containsKey(g),
                    child: Text(
                      'GPIO$g${widget.hw?.map.pin(g)?.adc == 2
                          ? ' · ADC2 (не работает с Wi-Fi!)'
                          : widget.hw?.map.pin(g)?.adc == 1
                          ? ' · ADC1'
                          : ''}'
                      '${widget.hw?.map.pin(g)?.note != null ? ' · ${widget.hw!.map.pin(g)!.note}' : ''}'
                      '${widget.used.containsKey(g) ? ' — ${widget.used[g]}' : ''}',
                      overflow: TextOverflow.ellipsis,
                      style: widget.used.containsKey(g)
                          ? const TextStyle(color: Colors.grey)
                          : null,
                    ),
                  ),
              ],
              onChanged: (v) => setState(() => _g = v),
            ),
            const SizedBox(height: 8),
            Text(
              'Появятся пин и сигнал; их можно потом поменять в конструкторе.',
              style: t.textTheme.bodySmall,
            ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: _g == null ? null : () => Navigator.pop(context, _g),
          child: const Text('Добавить'),
        ),
      ],
    );
  }
}
