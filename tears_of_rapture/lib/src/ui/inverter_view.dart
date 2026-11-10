import 'package:flutter/material.dart';

import '../device.dart';
import '../zap_models.dart';
import 'pins_card.dart';
import 'widgets.dart';
import 'zap_view.dart' show RunJob;

// ------------------------------------------------------------------ status

const _sun = Color(0xFFF5B700);
const _green = Color(0xFF2ECC71);

/// Inverter readings, grouped: sun, grid, battery, output (load), inverter.
class InverterCard extends StatelessWidget {
  const InverterCard({super.key, required this.device});

  final PumpDevice device;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final inv = device.zapStatus?.inverter;
    if (inv == null || inv.mode == 'off') {
      return SectionCard(
        title: 'Инвертор',
        icon: Icons.solar_power,
        child: Text(
          'Не подключён. Включите в «Инвертор: подключение» (COM-порт или симуляция).',
          style: t.textTheme.bodySmall,
        ),
      );
    }
    final d = inv.data;
    final stale = !inv.ok;
    final head = Row(
      children: [
        Icon(
          stale ? Icons.link_off : Icons.link,
          size: 16,
          color: stale ? t.colorScheme.error : _green,
        ),
        const SizedBox(width: 6),
        Expanded(
          child: Text(
            '${inv.mode == 'sim' ? 'СИМУЛЯЦИЯ' : inv.mode == 'emu' ? 'ЭМУЛЯТОР' : 'COM-порт'} · '
            '${stale ? (inv.link != null ? inv.link!.title : (inv.frames == 0 ? 'данных нет' : 'данные устарели')) : 'обновлено ${(inv.ageMs / 1000).toStringAsFixed(0)} с назад'}'
            '${inv.link != null && inv.link!.noReply > 0 ? ' · без ответа ${inv.link!.noReply} из ${inv.link!.queries}' : ''}'
            ' · кадров ${inv.frames}${inv.crcErrors > 0 ? ', ошибок CRC ${inv.crcErrors}' : ''}',
            style: t.textTheme.bodySmall,
          ),
        ),
      ],
    );
    if (d == null) {
      return SectionCard(
        title: 'Инвертор',
        icon: Icons.solar_power,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            head,
            const SizedBox(height: 8),
            if (inv.link != null)
              _LinkInfo(link: inv.link!)
            else
              Text(
                inv.mode == 'uart'
                    ? 'Ответов от инвертора нет. Проверьте TX/RX (их часто путают), преобразователь уровня и общий GND. '
                          'Если инвертор опрашивает другое устройство, включите «только слушать».'
                    : 'Ждём первые данные…',
                style: t.textTheme.bodySmall,
              ),
          ],
        ),
      );
    }

    String v(double x, [int digits = 0]) => x.toStringAsFixed(digits);
    final gridColor = d.hasGrid ? null : t.colorScheme.error;
    final flow = switch (d.gridFlow) {
      'export' => 'отдаём в сеть',
      'import' => 'берём из сети',
      _ => 'обмена нет',
    };
    final batColor = d.batCap < 25
        ? t.colorScheme.error
        : (d.batCap < 50 ? t.colorScheme.tertiary : _green);
    final loadColor = d.loadPct >= 90
        ? t.colorScheme.error
        : (d.loadPct >= 70 ? t.colorScheme.tertiary : null);
    final hotColor = d.tempInv >= 70
        ? t.colorScheme.error
        : (d.tempInv >= 55 ? t.colorScheme.tertiary : null);

    return SectionCard(
      title: 'Инвертор',
      icon: Icons.solar_power,
      child: Opacity(
        opacity: stale ? 0.5 : 1,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            head,
            const SizedBox(height: 10),
            _FlowLine(d: d),
            const SizedBox(height: 10),
            Wrap(
              spacing: 10,
              runSpacing: 10,
              children: [
                _Group(
                  icon: Icons.wb_sunny,
                  color: d.pvW > 0 ? _sun : null,
                  title: 'Солнечные панели',
                  big: '${d.pvW} Вт',
                  rows: [
                    ('Напряжение панелей', '${v(d.pv1V)} В'),
                    ('MPPT', mpptText(d.mppt1)),
                  ],
                ),
                _Group(
                  icon: d.hasGrid ? Icons.electrical_services : Icons.power_off,
                  color: gridColor,
                  title: 'Внешняя сеть',
                  big: d.hasGrid ? 'подключена' : 'нет сети',
                  rows: [
                    ('Напряжение на входе', '${v(d.gridV, 1)} В'),
                    ('Частота сети', '${v(d.gridHz, 1)} Гц'),
                    ('Сейчас', flow),
                    (
                      'Режим',
                      inv.feedGrid
                          ? 'гибрид: излишки в сеть'
                          : 'автономный: в сеть не отдаёт',
                    ),
                  ],
                ),
                _Group(
                  icon: Icons.battery_charging_full,
                  color: batColor,
                  title: 'Батареи',
                  big: '${v(d.batV, 1)} В',
                  fill: ((d.batV - 40) / (54 - 40)).clamp(0.0, 1.0),
                  fillLabel: 'из 54 В · ${d.batCap} %',
                  rows: [
                    ('Ток заряда', '${d.batChgA} А'),
                    ('Ток разряда', '${d.batDisA} А'),
                  ],
                ),
                _Group(
                  icon: Icons.power,
                  title: 'Выход (нагрузка)',
                  big: '${d.outW} Вт',
                  rows: [
                    ('Полная мощность', '${d.outVa} ВА'),
                    ('Напряжение выхода', '${v(d.outV, 1)} В'),
                    ('Частота выхода', '${v(d.outHz, 1)} Гц'),
                  ],
                ),
                _Group(
                  icon: Icons.developer_board,
                  color: loadColor ?? hotColor,
                  title: 'Инвертор',
                  big: '${d.loadPct} %',
                  fill: d.loadPct / 100,
                  fillLabel: 'загрузка',
                  rows: [
                    ('Температура', '${d.tempInv} °C'),
                    ('Режим работы', inverterModeText(d.workMode)),
                  ],
                ),
              ],
            ),
            if (inv.lastRaw.isNotEmpty)
              Padding(
                padding: const EdgeInsets.only(top: 8),
                child: SelectableText(
                  'GS: ${inv.lastRaw}',
                  style: t.textTheme.bodySmall?.copyWith(
                    fontFamily: 'Menlo',
                    fontSize: 10,
                  ),
                ),
              ),
          ],
        ),
      ),
    );
  }
}

/// COM-port diagnostics while no data comes: what is wrong and the raw bytes.
class _LinkInfo extends StatelessWidget {
  const _LinkInfo({required this.link});

  final InverterLink link;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final small = t.textTheme.bodySmall;
    final mono = small?.copyWith(fontFamily: 'Menlo', fontSize: 10);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(
          link.title,
          style: small?.copyWith(
            fontWeight: FontWeight.w600,
            color: link.good ? _green : t.colorScheme.error,
          ),
        ),
        if (link.hint.isNotEmpty) ...[
          const SizedBox(height: 4),
          Text(link.hint, style: small),
        ],
        const SizedBox(height: 6),
        Text(
          'Запросов ${link.queries}, без ответа ${link.noReply}, принято байт ${link.rxBytes}'
          '${link.protocol >= 0 ? ', протокол PI${link.protocol}' : ''}',
          style: small,
        ),
        if (link.lastRxHex.isNotEmpty)
          SelectableText('Последние байты: ${link.lastRxHex}', style: mono),
      ],
    );
  }
}

/// One-line energy flow: sun -> load, battery, grid.
class _FlowLine extends StatelessWidget {
  const _FlowLine({required this.d});

  final InverterData d;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    Widget item(IconData i, String s, Color? c) => Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        Icon(i, size: 16, color: c),
        const SizedBox(width: 3),
        Text(s, style: t.textTheme.labelMedium),
      ],
    );
    final bat = d.batChgA > 0
        ? '+${d.batChgA} А'
        : (d.batDisA > 0 ? '−${d.batDisA} А' : '0 А');
    return Wrap(
      spacing: 12,
      runSpacing: 4,
      crossAxisAlignment: WrapCrossAlignment.center,
      children: [
        item(Icons.wb_sunny, '${d.pvW} Вт', d.pvW > 0 ? _sun : null),
        item(Icons.east, '', t.colorScheme.outline),
        item(Icons.power, '${d.outW} Вт', null),
        item(
          Icons.battery_std,
          bat,
          d.batChgA > 0
              ? _green
              : (d.batDisA > 0 ? t.colorScheme.tertiary : null),
        ),
        item(
          d.gridFlow == 'export'
              ? Icons.upload
              : (d.gridFlow == 'import' ? Icons.download : Icons.remove),
          d.gridFlow == 'export'
              ? 'в сеть'
              : (d.gridFlow == 'import' ? 'из сети' : 'сеть'),
          d.hasGrid ? null : t.colorScheme.error,
        ),
      ],
    );
  }
}

class _Group extends StatelessWidget {
  const _Group({
    required this.icon,
    required this.title,
    required this.big,
    required this.rows,
    this.color,
    this.fill,
    this.fillLabel,
  });

  final IconData icon;
  final String title, big;
  final List<(String, String)> rows;
  final Color? color;
  final double? fill;
  final String? fillLabel;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return LayoutBuilder(
      builder: (context, box) {
        // two per row on wide screens, full width on a phone
        final w = box.maxWidth < 420 ? box.maxWidth : 270.0;
        return Container(
          width: w,
          padding: const EdgeInsets.all(10),
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(12),
            color: t.colorScheme.surfaceContainerHighest.withValues(alpha: 0.5),
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  Icon(icon, size: 18, color: color ?? t.colorScheme.primary),
                  const SizedBox(width: 6),
                  Expanded(child: Text(title, style: t.textTheme.labelMedium)),
                  Text(
                    big,
                    style: t.textTheme.titleMedium?.copyWith(
                      fontWeight: FontWeight.w600,
                      color: color,
                    ),
                  ),
                ],
              ),
              if (fill != null) ...[
                const SizedBox(height: 6),
                LinearProgressIndicator(
                  value: fill!.clamp(0.0, 1.0),
                  color: color,
                  minHeight: 5,
                  borderRadius: BorderRadius.circular(3),
                ),
                if (fillLabel != null)
                  Text(fillLabel!, style: t.textTheme.bodySmall),
              ],
              const SizedBox(height: 4),
              for (final (k, v) in rows)
                Padding(
                  padding: const EdgeInsets.symmetric(vertical: 1),
                  child: Row(
                    children: [
                      Expanded(
                        child: Text(
                          k,
                          style: t.textTheme.bodySmall?.copyWith(
                            color: t.colorScheme.onSurfaceVariant,
                          ),
                        ),
                      ),
                      const SizedBox(width: 8),
                      Flexible(
                        child: Text(
                          v,
                          textAlign: TextAlign.right,
                          style: t.textTheme.bodySmall,
                        ),
                      ),
                    ],
                  ),
                ),
            ],
          ),
        );
      },
    );
  }
}

// ------------------------------------------------------------------ settings

/// Simulator values the app can set: key, label, unit, group, is it a switch.
const simFields = [
  ('pv_w', 'Мощность панелей', 'Вт', 'Солнечные панели', false),
  ('pv_v', 'Напряжение панелей', 'В', 'Солнечные панели', false),
  ('grid', 'Сеть подключена', '', 'Внешняя сеть', true),
  ('grid_v', 'Напряжение на входе', 'В', 'Внешняя сеть', false),
  ('grid_hz', 'Частота сети', 'Гц', 'Внешняя сеть', false),
  ('bat_v', 'Напряжение батарей (до 54)', 'В', 'Батареи', false),
  ('bat_chg_a', 'Ток заряда', 'А', 'Батареи', false),
  ('bat_dis_a', 'Ток разряда', 'А', 'Батареи', false),
  ('bat_cap', 'Заряд', '%', 'Батареи', false),
  ('out_w', 'Нагрузка, активная мощность', 'Вт', 'Выход (нагрузка)', false),
  ('out_va', 'Полная мощность', 'ВА', 'Выход (нагрузка)', false),
  ('out_v', 'Напряжение выхода', 'В', 'Выход (нагрузка)', false),
  ('out_hz', 'Частота выхода', 'Гц', 'Выход (нагрузка)', false),
  ('load_pct', 'Загрузка инвертора', '%', 'Инвертор', false),
  ('temp_inv', 'Температура', '°C', 'Инвертор', false),
];

/// Live value of a simulator key in the status data (for hints).
dynamic _liveOf(InverterData? d, String key) => switch (key) {
  'pv_v' => d?.raw['pv1_v'],
  'grid' => d?.hasGrid,
  _ => d?.raw[key],
};

/// COM port and simulator share the same settings (pins, polling, mode of the
/// inverter); the simulator adds values that can be set by hand.
class InverterSettingsCard extends StatefulWidget {
  const InverterSettingsCard({
    super.key,
    required this.device,
    required this.run,
  });

  final PumpDevice device;
  final RunJob run;

  @override
  State<InverterSettingsCard> createState() => _InverterSettingsCardState();
}

class _InverterSettingsCardState extends State<InverterSettingsCard> {
  PumpDevice get d => widget.device;

  String _mode = 'off';
  int? _tx, _rx;
  bool _poll = true;
  bool _crc = true;
  bool _feed = true;
  final _interval = TextEditingController();
  final _rated = TextEditingController();
  InverterConfig? _loaded;

  // simulator drafts: key -> manual on/off, text
  final Map<String, bool> _manual = {};
  final Map<String, TextEditingController> _val = {};
  final Map<String, bool> _boolVal = {};
  bool _simDirty = false;

  void _fill(InverterConfig c) {
    _loaded = c;
    _mode = c.mode;
    _tx = c.txPin;
    _rx = c.rxPin;
    _poll = c.poll;
    _crc = c.checkCrc;
    _feed = c.feedGrid;
    _interval.text = '${(c.intervalMs / 1000).round()}';
    _rated.text = '${c.ratedVa}';
    _fillSim(c);
  }

  void _fillSim(InverterConfig c) {
    _simDirty = false;
    for (final (k, _, _, _, isBool) in simFields) {
      final v = c.sim[k];
      _manual[k] = v != null;
      if (isBool) {
        _boolVal[k] = v == true;
      } else {
        (_val[k] ??= TextEditingController()).text = v == null
            ? ''
            : (v is num && v == v.roundToDouble() ? '${v.toInt()}' : '$v');
      }
    }
  }

  @override
  void dispose() {
    _interval.dispose();
    _rated.dispose();
    for (final c in _val.values) {
      c.dispose();
    }
    super.dispose();
  }

  Future<void> _save(InverterConfig cfg) => widget.run(() async {
    await d.zapSetInverter(
      InverterConfig(
        mode: _mode,
        txPin: _tx ?? cfg.txPin,
        rxPin: _rx ?? cfg.rxPin,
        poll: _poll,
        intervalMs: ((int.tryParse(_interval.text.trim()) ?? 5) * 1000).clamp(
          1000,
          600000,
        ),
        checkCrc: _crc,
        feedGrid: _feed,
        ratedVa: (int.tryParse(_rated.text.trim()) ?? cfg.ratedVa).clamp(
          500,
          30000,
        ),
      ),
    );
    await d.refreshPins(quiet: true);
    if (d.zapConfig != null && mounted) {
      setState(() => _fill(d.zapConfig!.inverter));
    }
  }, 'Инвертор: настройки сохранены');

  Future<void> _saveSim({bool reset = false}) => widget.run(
    () async {
      final values = <String, dynamic>{};
      if (!reset) {
        for (final (k, _, _, _, isBool) in simFields) {
          if (_manual[k] != true) {
            values[k] = null;
          } else if (isBool) {
            values[k] = _boolVal[k] ?? true;
          } else {
            final n = num.tryParse(_val[k]!.text.trim().replaceAll(',', '.'));
            if (n == null) throw Exception('Симулятор: введите число для «$k»');
            values[k] = n;
          }
        }
      }
      await d.zapSetInverterSim(values, reset: reset);
      if (d.zapConfig != null && mounted) {
        setState(() => _fillSim(d.zapConfig!.inverter));
      }
    },
    reset
        ? 'Симулятор: все значения автоматические'
        : 'Симулятор: значения заданы',
  );

  @override
  Widget build(BuildContext context) {
    final cfg = d.zapConfig;
    if (cfg != null && _loaded == null) _fill(cfg.inverter);
    // pins moved in the «Пины» card: follow them
    if (cfg != null &&
        _loaded != null &&
        (cfg.inverter.txPin != _loaded!.txPin ||
            cfg.inverter.rxPin != _loaded!.rxPin)) {
      _tx = cfg.inverter.txPin;
      _rx = cfg.inverter.rxPin;
      _loaded = cfg.inverter;
    }
    final t = Theme.of(context);
    final map = d.pins;
    final uartPins =
        map?.role('uart') ?? cfg?.inverter.uartPins ?? const <int>[];

    Widget pinField(
      String label,
      int? value,
      ValueChanged<int?> on,
      String help,
    ) => DropdownButtonFormField<int>(
      key: ValueKey('inv-$label-$value'),
      initialValue: value,
      isExpanded: true,
      decoration: InputDecoration(labelText: label, helperText: help),
      items: map != null
          ? pinItems(map, uartPins, own: {'inv_tx', 'inv_rx'}, current: value)
          : [
              for (final p in uartPins)
                DropdownMenuItem(value: p, child: Text('GPIO$p')),
            ],
      onChanged: on,
    );

    return SectionCard(
      title: 'Инвертор: подключение',
      icon: Icons.cable,
      child: cfg == null
          ? const LinearProgressIndicator()
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                SegmentedButton<String>(
                  segments: const [
                    ButtonSegment(value: 'off', label: Text('Выкл')),
                    ButtonSegment(value: 'uart', label: Text('COM-порт')),
                    ButtonSegment(value: 'sim', label: Text('Симуляция')),
                  ],
                  selected: {_mode},
                  onSelectionChanged: (s) => setState(() => _mode = s.first),
                ),
                if (_mode != 'off') ...[
                  const SizedBox(height: 8),
                  Text(
                    _mode == 'sim'
                        ? 'Воображаемый инвертор на этих пинах: пины заняты так же, как для настоящего '
                              '(в карте пинов, проверка пересечений), но сигналов на них нет.'
                        : 'Настоящий инвертор: COM-порт через преобразователь уровня RS232 (MAX3232) и общий GND.',
                    style: t.textTheme.bodySmall,
                  ),
                  const SizedBox(height: 4),
                  Wrap(
                    spacing: 12,
                    runSpacing: 4,
                    children: [
                      SizedBox(
                        width: 260,
                        child: pinField(
                          'TX контроллера',
                          _tx,
                          (v) => setState(() => _tx = v),
                          '→ RX инвертора',
                        ),
                      ),
                      SizedBox(
                        width: 260,
                        child: pinField(
                          'RX контроллера',
                          _rx,
                          (v) => setState(() => _rx = v),
                          '← TX инвертора',
                        ),
                      ),
                    ],
                  ),
                  SwitchListTile(
                    contentPadding: EdgeInsets.zero,
                    dense: true,
                    value: _feed,
                    onChanged: _mode == 'sim'
                        ? (v) => setState(() => _feed = v)
                        : null,
                    title: Text(
                      _feed
                          ? 'Гибрид: отдавать излишки в сеть'
                          : 'Автономный (off-grid): в сеть не отдавать',
                    ),
                    subtitle: Text(
                      _mode == 'sim'
                          ? 'при полной батарее лишняя солнечная энергия уходит в сеть'
                          : 'переключение по COM-порту появится после проверки команды на вашем '
                                'инверторе; сейчас видно, отдаёт ли он энергию в сеть',
                    ),
                  ),
                  SwitchListTile(
                    contentPadding: EdgeInsets.zero,
                    dense: true,
                    value: _poll,
                    onChanged: (v) => setState(() => _poll = v),
                    title: const Text('Опрашивать инвертор'),
                    subtitle: const Text(
                      'выключите, если инвертор уже опрашивает другое устройство: '
                      'тогда контроллер только слушает ответы',
                    ),
                  ),
                  SwitchListTile(
                    contentPadding: EdgeInsets.zero,
                    dense: true,
                    value: _crc,
                    onChanged: (v) => setState(() => _crc = v),
                    title: const Text('Проверять CRC'),
                    subtitle: const Text('отбрасывать повреждённые кадры'),
                  ),
                  Wrap(
                    spacing: 12,
                    children: [
                      SizedBox(
                        width: 140,
                        child: TextField(
                          controller: _interval,
                          keyboardType: TextInputType.number,
                          decoration: const InputDecoration(
                            labelText: 'Период опроса',
                            suffixText: 'с',
                            isDense: true,
                          ),
                        ),
                      ),
                      SizedBox(
                        width: 160,
                        child: TextField(
                          controller: _rated,
                          keyboardType: TextInputType.number,
                          decoration: const InputDecoration(
                            labelText: 'Мощность инвертора',
                            suffixText: 'ВА',
                            isDense: true,
                          ),
                        ),
                      ),
                    ],
                  ),
                ],
                const SizedBox(height: 10),
                FilledButton.icon(
                  onPressed: d.online ? () => _save(cfg.inverter) : null,
                  icon: const Icon(Icons.save),
                  label: const Text('Сохранить'),
                ),
                if (_mode == 'sim' && cfg.inverter.mode == 'sim') ...[
                  const Divider(height: 28),
                  _simEditor(context, cfg.inverter),
                ],
                const SizedBox(height: 6),
                Text(
                  'Протокол PI18 (Easun / MPP Solar / Voltronic), 2400 бод 8N1. Пины TX/RX также '
                  'меняются в карточке «Пины».',
                  style: t.textTheme.bodySmall,
                ),
              ],
            ),
    );
  }

  Widget _simEditor(BuildContext context, InverterConfig c) {
    final t = Theme.of(context);
    final live = d.zapStatus?.inverter?.data;
    final groups = <String>[];
    for (final f in simFields) {
      if (!groups.contains(f.$4)) groups.add(f.$4);
    }
    String liveText(String k) {
      final v = _liveOf(live, k);
      if (v == null) return '—';
      if (v is bool) return v ? 'есть' : 'нет';
      return v is num && v != v.roundToDouble() ? v.toStringAsFixed(1) : '$v';
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('Значения симулятора', style: t.textTheme.titleSmall),
        Text(
          'Без галочки — автоматически (суточная модель: солнце днём, нагрузка меняется, '
          'короткое отключение сети ночью). С галочкой — ваше значение; остальные пересчитываются '
          '(ток батареи из солнца и нагрузки, загрузка из ВА…).',
          style: t.textTheme.bodySmall,
        ),
        for (final g in groups) ...[
          Padding(
            padding: const EdgeInsets.only(top: 10, bottom: 2),
            child: Text(g, style: t.textTheme.labelLarge),
          ),
          for (final (k, label, unit, group, isBool) in simFields)
            if (group == g)
              Padding(
                padding: const EdgeInsets.symmetric(vertical: 2),
                child: Row(
                  children: [
                    Checkbox(
                      value: _manual[k] ?? false,
                      onChanged: (v) => setState(() {
                        _manual[k] = v ?? false;
                        _simDirty = true;
                        if (v == true &&
                            !isBool &&
                            (_val[k]?.text.isEmpty ?? true)) {
                          _val[k]?.text = liveText(k) == '—'
                              ? '0'
                              : liveText(k);
                        }
                        if (v == true && isBool) {
                          _boolVal[k] = _liveOf(live, k) == true;
                        }
                      }),
                    ),
                    Expanded(child: Text(label, style: t.textTheme.bodyMedium)),
                    if (_manual[k] != true)
                      Text(
                        'авто: ${liveText(k)} $unit',
                        style: t.textTheme.bodySmall?.copyWith(
                          color: t.colorScheme.onSurfaceVariant,
                        ),
                      )
                    else if (isBool)
                      Switch(
                        value: _boolVal[k] ?? true,
                        onChanged: (v) => setState(() {
                          _boolVal[k] = v;
                          _simDirty = true;
                        }),
                      )
                    else
                      SizedBox(
                        width: 110,
                        child: TextField(
                          controller: _val[k],
                          keyboardType: const TextInputType.numberWithOptions(
                            decimal: true,
                          ),
                          textAlign: TextAlign.right,
                          onChanged: (_) => _simDirty = true,
                          decoration: InputDecoration(
                            isDense: true,
                            suffixText: unit,
                          ),
                        ),
                      ),
                  ],
                ),
              ),
        ],
        const SizedBox(height: 10),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            FilledButton.tonalIcon(
              onPressed: d.online ? () => _saveSim() : null,
              icon: const Icon(Icons.tune),
              label: Text(
                _simDirty ? 'Применить значения *' : 'Применить значения',
              ),
            ),
            TextButton.icon(
              onPressed: d.online ? () => _saveSim(reset: true) : null,
              icon: const Icon(Icons.autorenew),
              label: const Text('Всё автоматически'),
            ),
          ],
        ),
      ],
    );
  }
}
