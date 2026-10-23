import 'package:flutter/material.dart';

import '../device.dart';
import '../hw_models.dart';
import 'widgets.dart';

typedef RunPins = Future<void> Function(
  Future<void> Function() job, [
  String? done,
]);

/// Dropdown items for a pin role: occupied pins are shown but disabled, with
/// what occupies them; [own] are function ids of the thing being edited.
List<DropdownMenuItem<int>> pinItems(
  PinMap? map,
  List<int> candidates, {
  Set<String> own = const {},
  String? noneLabel,
  int? current,
}) {
  final list = [...candidates];
  if (current != null && current > 0 && !list.contains(current)) {
    list.add(current);
  }
  list.sort();
  return [
    if (noneLabel != null) DropdownMenuItem(value: 0, child: Text(noneLabel)),
    for (final p in list)
      () {
        final others = [
          for (final u in map?.usesOf(p) ?? const <PinUse>[])
            if (!own.contains(u.fn)) u.label,
        ];
        final info = map?.pin(p);
        final caps = [
          if (info?.adc == 1) 'ADC1',
          if (info?.adc == 2) 'ADC2',
          if (info?.note != null) info!.note!,
        ].join(' ');
        return DropdownMenuItem(
          value: p,
          enabled: others.isEmpty || p == current,
          child: Text(
            'GPIO$p${caps.isEmpty ? '' : '  · $caps'}'
            '${others.isEmpty ? '' : '  — занят: ${others.join(', ')}'}',
            overflow: TextOverflow.ellipsis,
            style: others.isEmpty || p == current
                ? null
                : const TextStyle(color: Colors.grey),
          ),
        );
      }(),
  ];
}

/// Pin map + editors: every function can be moved to another pin on the fly.
class PinsCard extends StatefulWidget {
  const PinsCard({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunPins run;

  @override
  State<PinsCard> createState() => _PinsCardState();
}

class _PinsCardState extends State<PinsCard> {
  PumpDevice get d => widget.device;

  // pump drafts
  final Map<String, int> _pin = {};
  final Map<String, bool> _high = {};
  final Map<String, String> _pull = {};
  // oled draft
  OledPins? _oled;
  // zap buttons draft
  List<ZapButton>? _btns;
  // zap inverter COM port draft
  int _invTx = 17, _invRx = 18;
  String _invMode = 'off';
  PinMap? _base; // map the drafts were made from
  bool _dirty = false;
  bool _showMap = false;

  void _load(PinMap m) {
    _base = m;
    _dirty = false;
    final p = m.pump;
    for (final fn in const ['pressure', 'button', 'pump', 'state', 'adc']) {
      _pin[fn] = p.pinOf(fn);
      _high[fn] = p.activeHigh(fn);
      _pull[fn] = p.pull(fn);
    }
    _oled = m.oled;
    _btns = m.buttons;
    final inv = (m.config['inverter'] as Map?) ?? const {};
    _invTx = (inv['tx_pin'] as num?)?.toInt() ?? 17;
    _invRx = (inv['rx_pin'] as num?)?.toInt() ?? 18;
    _invMode = inv['mode'] as String? ?? 'off';
  }

  void _touch(VoidCallback f) => setState(() {
    f();
    _dirty = true;
  });

  Future<void> _apply() async {
    final args = <String, dynamic>{'oled': _oled!.toArgs()};
    if (d.isZap) {
      args['buttons'] = [for (final b in _btns!) b.toArgs()];
      args['inverter'] = {'tx_pin': _invTx, 'rx_pin': _invRx};
    } else {
      for (final fn in const ['pressure', 'button', 'pump', 'state', 'adc']) {
        args[fn] = _pin[fn];
      }
      args['pressure_active_high'] = _high['pressure'];
      args['button_active_high'] = _high['button'];
      args['state_active_high'] = _high['state'];
      args['pump_active_low'] = !(_high['pump'] ?? true);
      args['pullup'] = {
        for (final fn in PumpPins.inputs) fn: _pull[fn] == 'up',
      };
      args['pulldown'] = {
        for (final fn in PumpPins.inputs) fn: _pull[fn] == 'down',
      };
    }
    await widget.run(() async {
      await d.setPins(args);
      final m = d.pins;
      if (m != null && mounted) setState(() => _load(m));
    }, 'Пины применены, контроллер перенастроен');
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final m = d.pins;
    if (m == null) {
      return SectionCard(
        title: 'Пины',
        icon: Icons.memory,
        child: d.pinsUnsupported
            ? const Text(
                'Эта прошивка не умеет менять пины на лету: обновите программу на контроллере.',
              )
            : const LinearProgressIndicator(),
      );
    }
    if (_base == null || (!_dirty && !identical(_base, m))) _load(m);

    return SectionCard(
      title: 'Пины',
      icon: Icons.memory,
      trailing: IconButton(
        tooltip: 'Перечитать',
        icon: const Icon(Icons.refresh),
        onPressed: () => widget.run(() async {
          await d.refreshPins();
          if (d.pins != null && mounted) setState(() => _load(d.pins!));
        }),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(
            '${m.board}. Изменения применяются сразу, без перепрошивки; '
            'контроллер проверяет, что пины не пересекаются.',
            style: t.textTheme.bodySmall,
          ),
          const SizedBox(height: 8),
          InkWell(
            onTap: () => setState(() => _showMap = !_showMap),
            child: Row(
              children: [
                Icon(_showMap ? Icons.expand_less : Icons.expand_more),
                Text('Карта пинов (${m.used.length} занято)'),
              ],
            ),
          ),
          if (_showMap) _map(context, m),
          const Divider(height: 24),
          if (d.isZap)
            ..._zapEditors(context, m)
          else
            ..._pumpEditors(context, m),
          const Divider(height: 24),
          ..._oledEditor(context, m),
          const SizedBox(height: 12),
          Row(
            children: [
              FilledButton.icon(
                onPressed: _dirty ? _apply : null,
                icon: const Icon(Icons.check),
                label: const Text('Применить'),
              ),
              const SizedBox(width: 8),
              if (_dirty)
                TextButton(
                  onPressed: () => setState(() => _load(m)),
                  child: const Text('Отменить'),
                ),
            ],
          ),
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- map

  Widget _map(BuildContext context, PinMap m) {
    final t = Theme.of(context);
    final pins = [...m.pins]..sort((a, b) => a.gpio.compareTo(b.gpio));
    return Padding(
      padding: const EdgeInsets.only(top: 8),
      child: Wrap(
        spacing: 6,
        runSpacing: 6,
        children: [
          for (final p in pins)
            () {
              final uses = m.usesOf(p.gpio);
              final used = uses.isNotEmpty;
              final bg = used
                  ? t.colorScheme.primaryContainer
                  : p.reserved != null
                  ? t.colorScheme.surfaceContainerHighest
                  : t.colorScheme.surface;
              return Tooltip(
                message: [
                  if (used) uses.map((u) => u.label).join(', '),
                  if (p.reserved != null) 'не использовать: ${p.reserved}',
                  if (p.note != null) p.note!,
                  if (p.rtc) 'RTC (ULP, удержание при перезагрузке)',
                  if (p.adc == 1) 'АЦП1',
                  if (p.adc == 2) 'АЦП2 (мешает Wi-Fi)',
                ].join('\n'),
                child: Container(
                  width: 112,
                  padding: const EdgeInsets.all(6),
                  decoration: BoxDecoration(
                    color: bg,
                    borderRadius: BorderRadius.circular(6),
                    border: Border.all(color: t.colorScheme.outlineVariant),
                  ),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        'GPIO${p.gpio}'
                        '${p.adc > 0 ? ' · A${p.adc}' : ''}',
                        style: t.textTheme.labelMedium,
                      ),
                      Text(
                        used
                            ? uses.map((u) => u.label).join(', ')
                            : p.reserved ?? p.note ?? 'свободен',
                        maxLines: 2,
                        overflow: TextOverflow.ellipsis,
                        style: t.textTheme.bodySmall?.copyWith(
                          color: used ? null : t.colorScheme.onSurfaceVariant,
                        ),
                      ),
                    ],
                  ),
                ),
              );
            }(),
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- pump

  static const _pumpFns = [
    ('pressure', 'Давление гидрофора', 'вход: активен = есть давление'),
    ('button', 'Кнопка пуска', 'вход: нажата = пуск насоса'),
    ('state', 'Состояние', 'вход: активен = включено'),
    ('pump', 'Насос / реле', 'выход'),
  ];

  List<Widget> _pumpEditors(BuildContext context, PinMap m) {
    final t = Theme.of(context);
    final ulp = m.role('ulp');
    return [
      Text('Функции насоса', style: t.textTheme.titleSmall),
      const SizedBox(height: 4),
      for (final (fn, title, hint) in _pumpFns)
        _fnRow(
          context,
          title: title,
          hint: hint,
          pin: DropdownButtonFormField<int>(
            key: ValueKey('pin-$fn-${_pin[fn]}'),
            initialValue: _pin[fn],
            isExpanded: true,
            decoration: const InputDecoration(labelText: 'Пин', isDense: true),
            items: pinItems(
              m,
              ulp,
              own: {fn},
              noneLabel: fn == 'pump' ? null : 'не подключён',
              current: _pin[fn],
            ),
            onChanged: (v) => _touch(() => _pin[fn] = v ?? 0),
          ),
          level: _levelPicker(
            fn == 'pump' ? 'Вкл. уровнем' : 'Активен при',
            _high[fn] ?? false,
            (v) => _touch(() => _high[fn] = v),
          ),
          pull: fn == 'pump'
              ? null
              : _pullPicker(
                  _pull[fn] ?? 'up',
                  (v) => _touch(() => _pull[fn] = v),
                ),
        ),
      _fnRow(
        context,
        title: 'Аналоговый уровень',
        hint: 'АЦП, 0…2,5 В; ADC2 (GPIO11–18) может не читаться при активном Wi-Fi',
        pin: DropdownButtonFormField<int>(
          key: ValueKey('pin-adc-${_pin['adc']}'),
          initialValue: _pin['adc'],
          isExpanded: true,
          decoration: const InputDecoration(labelText: 'Пин', isDense: true),
          items: pinItems(
            m,
            m.role('adc'),
            own: {'adc'},
            noneLabel: 'не подключён',
            current: _pin['adc'],
          ),
          onChanged: (v) => _touch(() => _pin['adc'] = v ?? 0),
        ),
      ),
      Text(
        'Входы и выход насоса работают в сопроцессоре ULP: подходят только RTC-пины '
        '(GPIO1–18, 21).',
        style: t.textTheme.bodySmall,
      ),
    ];
  }

  Widget _fnRow(
    BuildContext context, {
    required String title,
    required String hint,
    required Widget pin,
    Widget? level,
    Widget? pull,
  }) {
    final t = Theme.of(context);
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 6),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(title, style: t.textTheme.bodyMedium),
          Text(hint, style: t.textTheme.bodySmall),
          const SizedBox(height: 4),
          Wrap(
            spacing: 12,
            runSpacing: 8,
            crossAxisAlignment: WrapCrossAlignment.center,
            children: [
              SizedBox(width: 260, child: pin),
              ?level,
              ?pull,
            ],
          ),
        ],
      ),
    );
  }

  Widget _levelPicker(String label, bool high, ValueChanged<bool> on) => Row(
    mainAxisSize: MainAxisSize.min,
    children: [
      Text('$label '),
      SegmentedButton<bool>(
        segments: const [
          ButtonSegment(value: false, label: Text('0')),
          ButtonSegment(value: true, label: Text('1')),
        ],
        selected: {high},
        showSelectedIcon: false,
        onSelectionChanged: (s) => on(s.first),
      ),
    ],
  );

  Widget _pullPicker(String pull, ValueChanged<String> on) =>
      SegmentedButton<String>(
        segments: const [
          ButtonSegment(value: 'up', label: Text('к +3,3 В')),
          ButtonSegment(value: 'down', label: Text('к GND')),
          ButtonSegment(value: 'none', label: Text('без подтяжки')),
        ],
        selected: {pull},
        showSelectedIcon: false,
        onSelectionChanged: (s) => on(s.first),
      );

  // ---------------------------------------------------------------- zap

  List<Widget> _zapEditors(BuildContext context, PinMap m) {
    final t = Theme.of(context);
    final channels = d.zapConfig?.channels ?? const [];
    // live pressed state comes with the status (polled), the rest from the pin map
    final live = <int, ZapButton>{
      for (final b in (d.zapStatus?.raw['buttons'] as List? ?? const []))
        if (b is Map)
          (b['n'] as num).toInt(): ZapButton.fromJson({
            ...b.cast<String, dynamic>(),
            'used': true,
          }),
    };
    Widget invPin(String label, String help, int value, ValueChanged<int> on) =>
        SizedBox(
          width: 260,
          child: DropdownButtonFormField<int>(
            key: ValueKey('pins-inv-$label-$value'),
            initialValue: value,
            isExpanded: true,
            decoration: InputDecoration(
              labelText: label,
              helperText: help,
              isDense: true,
            ),
            items: pinItems(
              m,
              m.role('uart'),
              own: {'inv_tx', 'inv_rx'},
              current: value,
            ),
            onChanged: (v) => _touch(() => on(v ?? value)),
          ),
        );
    return [
      Text('COM-порт инвертора', style: t.textTheme.titleSmall),
      Text(switch (_invMode) {
        'uart' => 'настоящий инвертор через преобразователь RS232',
        'sim' => 'симуляция: пины заняты, сигналов нет',
        _ => 'инвертор выключен: пины свободны, пока его не включить',
      }, style: t.textTheme.bodySmall),
      const SizedBox(height: 6),
      Wrap(
        spacing: 12,
        runSpacing: 8,
        children: [
          invPin('TX контроллера', '→ RX инвертора', _invTx, (v) => _invTx = v),
          invPin('RX контроллера', '← TX инвертора', _invRx, (v) => _invRx = v),
        ],
      ),
      const Divider(height: 24),
      Text('Кнопки и контакты', style: t.textTheme.titleSmall),
      Text(
        'Каналы и вход напряжения меняются в их карточках; '
        'здесь видно, кто какой пин занимает.',
        style: t.textTheme.bodySmall,
      ),
      for (var i = 0; i < _btns!.length; i++)
        () {
          final b = _btns![i];
          void set(ZapButton nb) => _touch(() => _btns![i] = nb);
          return Padding(
            padding: const EdgeInsets.only(top: 8),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                SwitchListTile(
                  contentPadding: EdgeInsets.zero,
                  title: Text('Кнопка ${b.n + 1}'),
                  subtitle: b.used && live[b.n] != null
                      ? Text(
                          '${live[b.n]!.pressed ? 'нажата' : 'отпущена'} · нажатий ${live[b.n]!.presses}',
                        )
                      : null,
                  value: b.used,
                  onChanged: (v) => set(b.copyWith(used: v)),
                ),
                if (b.used)
                  Wrap(
                    spacing: 12,
                    runSpacing: 8,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      SizedBox(
                        width: 260,
                        child: DropdownButtonFormField<int>(
                          key: ValueKey('btn-$i-${b.pin}'),
                          initialValue: b.pin,
                          isExpanded: true,
                          decoration: const InputDecoration(
                            labelText: 'Пин',
                            isDense: true,
                          ),
                          items: pinItems(
                            m,
                            m.role('input'),
                            own: {'btn$i'},
                            current: b.pin,
                          ),
                          onChanged: (v) => set(b.copyWith(pin: v)),
                        ),
                      ),
                      _levelPicker(
                        'Нажата при',
                        b.activeHigh,
                        (v) => set(b.copyWith(activeHigh: v)),
                      ),
                      _pullPicker(b.pull, (v) => set(b.copyWith(pull: v))),
                      SizedBox(
                        width: 280,
                        child: DropdownButtonFormField<String>(
                          initialValue: b.action,
                          isExpanded: true,
                          decoration: const InputDecoration(
                            labelText: 'Действие',
                            isDense: true,
                          ),
                          items: [
                            for (final e in ZapButton.actions.entries)
                              DropdownMenuItem(
                                value: e.key,
                                child: Text(e.value),
                              ),
                          ],
                          onChanged: (v) => set(b.copyWith(action: v)),
                        ),
                      ),
                      if (b.needsChannel)
                        SizedBox(
                          width: 220,
                          child: DropdownButtonFormField<int>(
                            initialValue: channels.any((c) => c.id == b.target)
                                ? b.target
                                : null,
                            isExpanded: true,
                            decoration: const InputDecoration(
                              labelText: 'Канал',
                              isDense: true,
                            ),
                            items: [
                              for (final c in channels)
                                DropdownMenuItem(
                                  value: c.id,
                                  child: Text('${c.name} (GPIO${c.pin})'),
                                ),
                            ],
                            onChanged: (v) =>
                                set(b.copyWith(target: v ?? b.target)),
                          ),
                        ),
                      if (b.action == 'timer')
                        SizedBox(
                          width: 120,
                          child: TextFormField(
                            initialValue: '${b.minutes == 0 ? 30 : b.minutes}',
                            keyboardType: TextInputType.number,
                            decoration: const InputDecoration(
                              labelText: 'Минут',
                              isDense: true,
                            ),
                            onChanged: (v) => set(
                              b.copyWith(minutes: int.tryParse(v) ?? b.minutes),
                            ),
                          ),
                        ),
                    ],
                  ),
              ],
            ),
          );
        }(),
    ];
  }

  // ---------------------------------------------------------------- OLED

  List<Widget> _oledEditor(BuildContext context, PinMap m) {
    final t = Theme.of(context);
    final o = _oled!;
    final live = m.oled;
    void set(OledPins n) => _touch(() => _oled = n);
    OledPins copy({bool? enabled, int? sda, int? scl, int? addr}) => OledPins(
      enabled: enabled ?? o.enabled,
      sda: sda ?? o.sda,
      scl: scl ?? o.scl,
      addr: addr ?? o.addr,
      found: o.found,
    );
    return [
      SwitchListTile(
        contentPadding: EdgeInsets.zero,
        title: const Text('Экран OLED (SSD1306, I²C)'),
        subtitle: Text(
          !live.enabled
              ? 'выключен'
              : live.found
              ? 'найден на SDA GPIO${live.sda}, SCL GPIO${live.scl}'
              : 'не отвечает на SDA GPIO${live.sda}, SCL GPIO${live.scl}: проверьте провода и адрес',
          style: TextStyle(
            color: live.enabled && !live.found ? t.colorScheme.error : null,
          ),
        ),
        value: o.enabled,
        onChanged: (v) => set(copy(enabled: v)),
      ),
      if (o.enabled)
        Wrap(
          spacing: 12,
          runSpacing: 8,
          children: [
            for (final (key, label) in const [('sda', 'SDA'), ('scl', 'SCL')])
              SizedBox(
                width: 220,
                child: DropdownButtonFormField<int>(
                  key: ValueKey('oled-$key-${key == 'sda' ? o.sda : o.scl}'),
                  initialValue: key == 'sda' ? o.sda : o.scl,
                  isExpanded: true,
                  decoration: InputDecoration(labelText: label, isDense: true),
                  items: pinItems(
                    m,
                    m.role('i2c'),
                    own: {'oled_sda', 'oled_scl'},
                    current: key == 'sda' ? o.sda : o.scl,
                  ),
                  onChanged: (v) =>
                      set(key == 'sda' ? copy(sda: v) : copy(scl: v)),
                ),
              ),
            SegmentedButton<int>(
              segments: const [
                ButtonSegment(value: 0x3C, label: Text('0x3C')),
                ButtonSegment(value: 0x3D, label: Text('0x3D')),
              ],
              selected: {o.addr},
              showSelectedIcon: false,
              onSelectionChanged: (s) => set(copy(addr: s.first)),
            ),
          ],
        ),
    ];
  }
}
