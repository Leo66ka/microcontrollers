import 'package:flutter/material.dart';

import '../device.dart';
import '../models.dart';
import '../zap_models.dart';
import 'pins_card.dart';
import 'widgets.dart';

export 'inverter_view.dart';

typedef RunJob = Future<void> Function(Future<void> Function(), [String?]);

String _volts(int mv) => mv < 0 ? '—' : '${(mv / 1000).toStringAsFixed(2)} В';

// ------------------------------------------------------------------ power

class ZapPowerCard extends StatelessWidget {
  const ZapPowerCard({super.key, required this.device});

  final PumpDevice device;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final st = device.zapStatus;
    final p = device.zapConfig?.power;
    if (st == null) {
      return const SectionCard(
        title: 'Питание',
        icon: Icons.bolt,
        child: LinearProgressIndicator(),
      );
    }
    final color = st.shed == 'high'
        ? t.colorScheme.error
        : st.shed == 'low'
        ? t.colorScheme.tertiary
        : const Color(0xFF2ECC71);
    double? fill;
    if (p != null && p.lowMv > 0 && st.mv >= 0) {
      final lo = p.highMv > 0 ? p.highMv : p.lowMv - 2000;
      final hi = p.lowMv + 2000;
      fill = ((st.mv - lo) / (hi - lo)).clamp(0.0, 1.0);
    }
    return SectionCard(
      title: 'Питание',
      icon: Icons.bolt,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(Icons.battery_charging_full, size: 56, color: color),
              const SizedBox(width: 16),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      !st.hasSensor ? 'нет датчика' : _volts(st.mv),
                      style: t.textTheme.headlineMedium?.copyWith(
                        fontWeight: FontWeight.w600,
                      ),
                    ),
                    Text(
                      !st.hasSensor
                          ? 'Задайте источник напряжения: пин АЦП или батарея инвертора'
                          : shedText(st.shed),
                      style: TextStyle(color: !st.hasSensor ? null : color),
                    ),
                    const SizedBox(height: 4),
                    Text(
                      'Каналов включено: ${st.onCount} из ${st.channels.length}',
                      style: t.textTheme.bodySmall,
                    ),
                  ],
                ),
              ),
            ],
          ),
          if (fill != null) ...[
            const SizedBox(height: 12),
            LinearProgressIndicator(value: fill, color: color, minHeight: 8),
            const SizedBox(height: 4),
            Text(
              'низкий приоритет отключается ниже ${_volts(p!.lowMv)}'
              '${p.highMv > 0 ? ', высокий — ниже ${_volts(p.highMv)}' : ''}; '
              'возврат выше порога + ${_volts(p.hystMv)}',
              style: t.textTheme.bodySmall,
            ),
          ],
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ channels

class ZapChannelsCard extends StatelessWidget {
  const ZapChannelsCard({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunJob run;

  Future<void> _timer(BuildContext context, ZapChannel c) async {
    final ctrl = TextEditingController(text: '30');
    final minutes = await showDialog<int>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text('Таймер «${c.name}»'),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text('Включить на время, потом выключить:'),
            const SizedBox(height: 8),
            Wrap(
              spacing: 8,
              runSpacing: 8,
              children: [
                for (final m in [5, 15, 30, 60, 120, 240])
                  ActionChip(
                    label: Text(m < 60 ? '$m мин' : '${m ~/ 60} ч'),
                    onPressed: () => Navigator.pop(ctx, m),
                  ),
              ],
            ),
            TextField(
              controller: ctrl,
              keyboardType: TextInputType.number,
              decoration: const InputDecoration(
                labelText: 'Своё время',
                suffixText: 'мин',
              ),
            ),
          ],
        ),
        actions: [
          if (c.timerLeftMs > 0)
            TextButton(
              onPressed: () => Navigator.pop(ctx, 0),
              child: const Text('Отменить таймер'),
            ),
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Закрыть'),
          ),
          FilledButton(
            onPressed: () =>
                Navigator.pop(ctx, int.tryParse(ctrl.text.trim()) ?? 0),
            child: const Text('Запустить'),
          ),
        ],
      ),
    );
    if (minutes == null) return;
    await run(
      () => device.zapTimer(c.id, minutes * 60),
      minutes == 0
          ? 'Таймер отменён'
          : '«${c.name}» включён на ${fmtDuration(minutes * 60000)}',
    );
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final st = device.zapStatus;
    final cfg = device.zapConfig;
    final full =
        cfg != null && st != null && st.channels.length >= cfg.maxChannels;
    return SectionCard(
      title: 'Каналы',
      icon: Icons.electrical_services,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (st == null)
            const LinearProgressIndicator()
          else if (st.channels.isEmpty)
            const Padding(
              padding: EdgeInsets.only(bottom: 8),
              child: Text(
                'Каналов пока нет. Добавьте нагрузку: реле, лампу, инвертор…',
              ),
            ),
          for (final c in st?.channels ?? const <ZapChannel>[])
            Padding(
              padding: const EdgeInsets.only(bottom: 6),
              child: Container(
                padding: const EdgeInsets.all(10),
                decoration: BoxDecoration(
                  borderRadius: BorderRadius.circular(10),
                  color: c.on
                      ? t.colorScheme.primaryContainer
                      : t.colorScheme.surfaceContainerHighest.withValues(
                          alpha: 0.5,
                        ),
                ),
                child: Row(
                  children: [
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Row(
                            children: [
                              Flexible(
                                child: Text(
                                  c.name,
                                  style: t.textTheme.titleSmall,
                                  overflow: TextOverflow.ellipsis,
                                ),
                              ),
                              const SizedBox(width: 6),
                              _PrioChip(c.priority),
                            ],
                          ),
                          Text(
                            [
                              'GPIO${c.pin}${c.activeLow ? ' (реле от 0)' : ''}',
                              c.shed
                                  ? 'ОТКЛЮЧЁН РАЗГРУЗКОЙ'
                                  : (c.on ? 'вкл' : 'выкл'),
                              sourceText(c.source),
                              if (c.timerLeftMs > 0)
                                'таймер ${fmtDuration(c.timerLeftMs)}',
                              if (c.schedEnabled) '${c.schedOn}–${c.schedOff}',
                            ].join(' · '),
                            style: t.textTheme.bodySmall?.copyWith(
                              color: c.shed ? t.colorScheme.error : null,
                            ),
                          ),
                        ],
                      ),
                    ),
                    IconButton(
                      tooltip: 'Таймер',
                      icon: Icon(
                        c.timerLeftMs > 0 ? Icons.timer : Icons.timer_outlined,
                      ),
                      onPressed: device.online
                          ? () => _timer(context, c)
                          : null,
                    ),
                    IconButton(
                      tooltip: 'Настроить',
                      icon: const Icon(Icons.edit),
                      onPressed: device.online && cfg != null
                          ? () => showDialog(
                              context: context,
                              builder: (_) => ZapChannelDialog(
                                device: device,
                                config: cfg,
                                channel: c,
                                run: run,
                              ),
                            )
                          : null,
                    ),
                    Switch(
                      value: c.requested,
                      onChanged: device.online
                          ? (v) => run(() => device.zapSwitch(c.id, v))
                          : null,
                    ),
                  ],
                ),
              ),
            ),
          const SizedBox(height: 6),
          FilledButton.tonalIcon(
            onPressed: device.online && cfg != null && !full
                ? () => showDialog(
                    context: context,
                    builder: (_) =>
                        ZapChannelDialog(device: device, config: cfg, run: run),
                  )
                : null,
            icon: const Icon(Icons.add),
            label: Text(
              full ? 'Все ${cfg.maxChannels} каналов заняты' : 'Добавить канал',
            ),
          ),
          const SizedBox(height: 6),
          Text(
            'Переключатель — ручное управление (отменяет таймер; при расписании действует до его следующего '
            'переключения). Приоритет решает, что отключится при просадке напряжения.',
            style: t.textTheme.bodySmall,
          ),
        ],
      ),
    );
  }
}

class _PrioChip extends StatelessWidget {
  const _PrioChip(this.p);

  final ZapPriority p;

  @override
  Widget build(BuildContext context) {
    final cs = Theme.of(context).colorScheme;
    final color = switch (p) {
      ZapPriority.absolute => cs.error,
      ZapPriority.high => cs.tertiary,
      ZapPriority.low => cs.outline,
    };
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 1),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(10),
        border: Border.all(color: color),
      ),
      child: Text(
        priorityText(p),
        style: Theme.of(context).textTheme.labelSmall?.copyWith(color: color),
      ),
    );
  }
}

// ------------------------------------------------------------------ channel editor

class ZapChannelDialog extends StatefulWidget {
  const ZapChannelDialog({
    super.key,
    required this.device,
    required this.config,
    this.channel,
    required this.run,
  });

  final PumpDevice device;
  final ZapConfig config;
  final ZapChannel? channel; // null = new
  final RunJob run;

  @override
  State<ZapChannelDialog> createState() => _ZapChannelDialogState();
}

class _ZapChannelDialogState extends State<ZapChannelDialog> {
  late final _name = TextEditingController(text: widget.channel?.name ?? '');
  late int? _pin = widget.channel?.pin;
  late bool _activeLow = widget.channel?.activeLow ?? false;
  late ZapPriority _prio = widget.channel?.priority ?? ZapPriority.low;
  late bool _sched = widget.channel?.schedEnabled ?? false;
  late TimeOfDay _on = _parse(
    widget.channel?.schedOn,
    const TimeOfDay(hour: 8, minute: 0),
  );
  late TimeOfDay _off = _parse(
    widget.channel?.schedOff,
    const TimeOfDay(hour: 20, minute: 0),
  );

  static TimeOfDay _parse(String? s, TimeOfDay def) {
    final p = s?.split(':');
    if (p == null || p.length != 2 || (s == '00:00')) return def;
    return TimeOfDay(
      hour: int.tryParse(p[0]) ?? def.hour,
      minute: int.tryParse(p[1]) ?? def.minute,
    );
  }

  String _fmt(TimeOfDay t) =>
      '${t.hour.toString().padLeft(2, '0')}:${t.minute.toString().padLeft(2, '0')}';

  List<int> get _freePins {
    final used = {
      for (final c in widget.config.channels)
        if (c.id != widget.channel?.id) c.pin,
      if (widget.config.power.adcPin > 0) widget.config.power.adcPin,
    };
    return widget.config.allowedPins.where((p) => !used.contains(p)).toList();
  }

  Future<void> _save() async {
    final name = _name.text.trim();
    if (name.isEmpty || _pin == null) return;
    final args = <String, dynamic>{
      if (widget.channel != null) 'ch': widget.channel!.id,
      'name': name,
      'pin': _pin,
      'active_low': _activeLow,
      'priority': _prio.name,
      'schedule': {'enabled': _sched, 'on': _fmt(_on), 'off': _fmt(_off)},
    };
    Navigator.pop(context);
    await widget.run(
      () => widget.device.zapSetChannel(args),
      'Канал «$name» сохранён',
    );
  }

  Future<void> _delete() async {
    final c = widget.channel!;
    Navigator.pop(context);
    await widget.run(
      () => widget.device.zapDeleteChannel(c.id),
      'Канал «${c.name}» удалён',
    );
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final pins = _freePins;
    if (_pin != null && !pins.contains(_pin)) pins.insert(0, _pin!);
    return AlertDialog(
      title: Text(
        widget.channel == null
            ? 'Новый канал'
            : 'Канал «${widget.channel!.name}»',
      ),
      content: SizedBox(
        width: 460,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              TextField(
                controller: _name,
                maxLength: 15,
                decoration: const InputDecoration(
                  labelText: 'Название',
                  hintText: 'Инвертор, Бойлер, Свет…',
                ),
              ),
              DropdownButtonFormField<int>(
                initialValue: _pin,
                decoration: const InputDecoration(labelText: 'Пин (GPIO)'),
                isExpanded: true,
                items: widget.device.pins != null
                    ? pinItems(
                        widget.device.pins,
                        widget.config.allowedPins,
                        own: {'ch${widget.channel?.id}'},
                        current: _pin,
                      )
                    : [
                        for (final p in pins)
                          DropdownMenuItem(value: p, child: Text('GPIO$p')),
                      ],
                onChanged: (v) => setState(() => _pin = v),
              ),
              CheckboxListTile(
                contentPadding: EdgeInsets.zero,
                value: _activeLow,
                onChanged: (v) => setState(() => _activeLow = v ?? false),
                title: const Text('Реле включается нулём (active low)'),
                subtitle: const Text('у многих модулей реле вход инверсный'),
              ),
              const SizedBox(height: 8),
              Text('Приоритет', style: t.textTheme.titleSmall),
              const SizedBox(height: 6),
              SegmentedButton<ZapPriority>(
                segments: [
                  for (final p in ZapPriority.values)
                    ButtonSegment(value: p, label: Text(priorityText(p))),
                ],
                selected: {_prio},
                onSelectionChanged: (s) => setState(() => _prio = s.first),
              ),
              const SizedBox(height: 4),
              Text(priorityHint(_prio), style: t.textTheme.bodySmall),
              const SizedBox(height: 12),
              SwitchListTile(
                contentPadding: EdgeInsets.zero,
                value: _sched,
                onChanged: (v) => setState(() => _sched = v),
                title: const Text('Расписание (каждый день)'),
                subtitle: const Text(
                  'через полночь тоже можно, например 22:00–06:00',
                ),
              ),
              if (_sched)
                Row(
                  children: [
                    Expanded(
                      child: OutlinedButton(
                        onPressed: () async {
                          final v = await showTimePicker(
                            context: context,
                            initialTime: _on,
                          );
                          if (v != null) setState(() => _on = v);
                        },
                        child: Text('Вкл ${_fmt(_on)}'),
                      ),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: OutlinedButton(
                        onPressed: () async {
                          final v = await showTimePicker(
                            context: context,
                            initialTime: _off,
                          );
                          if (v != null) setState(() => _off = v);
                        },
                        child: Text('Выкл ${_fmt(_off)}'),
                      ),
                    ),
                  ],
                ),
            ],
          ),
        ),
      ),
      actions: [
        if (widget.channel != null)
          TextButton(
            style: TextButton.styleFrom(foregroundColor: t.colorScheme.error),
            onPressed: _delete,
            child: const Text('Удалить'),
          ),
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Отмена'),
        ),
        FilledButton(onPressed: _save, child: const Text('Сохранить')),
      ],
    );
  }
}

// ------------------------------------------------------------------ power settings

class ZapPowerSettingsCard extends StatefulWidget {
  const ZapPowerSettingsCard({
    super.key,
    required this.device,
    required this.run,
  });

  final PumpDevice device;
  final RunJob run;

  @override
  State<ZapPowerSettingsCard> createState() => _ZapPowerSettingsCardState();
}

class _ZapPowerSettingsCardState extends State<ZapPowerSettingsCard> {
  int _adcPin = 0;
  String _src = 'adc';
  final _divider = TextEditingController();
  final _low = TextEditingController();
  final _high = TextEditingController();
  final _hyst = TextEditingController();
  final _delay = TextEditingController();
  ZapPower? _loaded;

  String _v(int mv) => mv == 0 ? '0' : (mv / 1000).toStringAsFixed(2);
  int _mv(TextEditingController c) =>
      ((double.tryParse(c.text.replaceAll(',', '.')) ?? 0) * 1000).round();

  void _fill(ZapPower p) {
    _loaded = p;
    _adcPin = p.adcPin;
    _src = p.voltSrc;
    _divider.text = p.divider.toStringAsFixed(
      p.divider == p.divider.roundToDouble() ? 0 : 2,
    );
    _low.text = _v(p.lowMv);
    _high.text = _v(p.highMv);
    _hyst.text = _v(p.hystMv);
    _delay.text = '${p.delayMs ~/ 1000}';
  }

  @override
  Widget build(BuildContext context) {
    final cfg = widget.device.zapConfig;
    if (cfg != null && _loaded == null) _fill(cfg.power);
    final t = Theme.of(context);
    final used = {for (final c in cfg?.channels ?? const <ZapChannel>[]) c.pin};

    Widget field(
      String label,
      TextEditingController c,
      String suffix,
      String help,
    ) => Padding(
      padding: const EdgeInsets.only(bottom: 10),
      child: TextField(
        controller: c,
        keyboardType: const TextInputType.numberWithOptions(decimal: true),
        decoration: InputDecoration(
          labelText: label,
          suffixText: suffix,
          helperText: help,
          isDense: true,
        ),
      ),
    );

    return SectionCard(
      title: 'Измерение напряжения и разгрузка',
      icon: Icons.settings,
      child: cfg == null
          ? const LinearProgressIndicator()
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  'Откуда брать напряжение для разгрузки',
                  style: t.textTheme.titleSmall,
                ),
                const SizedBox(height: 6),
                SegmentedButton<String>(
                  segments: const [
                    ButtonSegment(value: 'adc', label: Text('Пин АЦП')),
                    ButtonSegment(
                      value: 'inverter',
                      label: Text('Батарея инвертора'),
                    ),
                  ],
                  selected: {_src},
                  onSelectionChanged: (s) => setState(() => _src = s.first),
                ),
                const SizedBox(height: 10),
                if (_src == 'adc')
                  DropdownButtonFormField<int>(
                    initialValue: _adcPin,
                    decoration: const InputDecoration(
                      labelText: 'Пин АЦП',
                      helperText: 'вход делителя напряжения (GPIO1–10); не более ~2,5 В на пине',
                    ),
                    items: [
                      const DropdownMenuItem(
                        value: 0,
                        child: Text('нет (не измерять)'),
                      ),
                      for (final p in cfg.adcPins)
                        if (!used.contains(p))
                          DropdownMenuItem(value: p, child: Text('GPIO$p')),
                    ],
                    onChanged: (v) => setState(() => _adcPin = v ?? 0),
                  ),
                const SizedBox(height: 10),
                if (_src == 'adc')
                  field(
                    'Коэффициент делителя',
                    _divider,
                    '×',
                    'напряжение = на пине × коэффициент (100к/10к → 11)',
                  ),
                field(
                  'Порог низкого приоритета',
                  _low,
                  'В',
                  'ниже — отключаются «низкие»; 0 — не отключать',
                ),
                field(
                  'Порог высокого приоритета',
                  _high,
                  'В',
                  'ниже — отключаются и «высокие»; меньше первого; 0 — нет',
                ),
                field(
                  'Гистерезис',
                  _hyst,
                  'В',
                  'нагрузки вернутся выше порога + это значение',
                ),
                field(
                  'Задержка',
                  _delay,
                  'с',
                  'напряжение должно быть ниже порога столько времени подряд',
                ),
                FilledButton.icon(
                  onPressed: widget.device.online
                      ? () => widget.run(() async {
                          await widget.device.zapSetPower(
                            ZapPower(
                              adcPin: _adcPin,
                              divider:
                                  double.tryParse(
                                    _divider.text.replaceAll(',', '.'),
                                  ) ??
                                  11,
                              lowMv: _mv(_low),
                              highMv: _mv(_high),
                              hystMv: _mv(_hyst),
                              delayMs:
                                  (int.tryParse(_delay.text.trim()) ?? 10) *
                                  1000,
                              voltSrc: _src,
                            ),
                          );
                          if (widget.device.zapConfig != null) {
                            setState(
                              () => _fill(widget.device.zapConfig!.power),
                            );
                          }
                        }, 'Сохранено в контроллере')
                      : null,
                  icon: const Icon(Icons.save),
                  label: const Text('Сохранить'),
                ),
                const SizedBox(height: 6),
                Text(
                  'Абсолютный приоритет не отключается никогда. Пример для батареи 12 В: низкий 12,0 В, '
                  'высокий 11,5 В, гистерезис 0,5 В.',
                  style: t.textTheme.bodySmall,
                ),
              ],
            ),
    );
  }
}

/// Shows the channel editor for the first channel (used by widget tests).
class ZapChannelTestHost extends StatelessWidget {
  const ZapChannelTestHost({super.key, required this.device});

  final PumpDevice device;

  @override
  Widget build(BuildContext context) => ZapChannelDialog(
    device: device,
    config: device.zapConfig!,
    channel: device.zapStatus!.channels.first,
    run: (job, [msg]) => job(),
  );
}

// ------------------------------------------------------------------ inverter
