import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';

import '../../device.dart';
import '../../rapture_models.dart';
import '../widgets.dart';
import '../zap_view.dart' show RunJob;
import 'icons.dart';

/// "timers" modules of the board, like a smart plug app: schedule, countdown,
/// cycle, random, inching. Every change goes to this one module only (mod_set).
class TimersPanel extends StatelessWidget {
  const TimersPanel({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunJob run;

  @override
  Widget build(BuildContext context) {
    final mods = [
      for (final m in (device.preset?['modules'] as List? ?? const []))
        if (m is Map && m['type'] == 'timers') m.cast<String, dynamic>(),
    ];
    return Column(
      children: [
        for (final m in mods)
          TimersCard(
            key: ValueKey('tm${m['id']}'),
            device: device,
            cfg: m,
            run: run,
          ),
      ],
    );
  }
}

const _dayShort = ['Пн', 'Вт', 'Ср', 'Чт', 'Пт', 'Сб', 'Вс'];

String daysText(String d) {
  final set = {for (final c in (d.isEmpty ? '1234567' : d).split('')) c};
  if (set.length == 7) return 'Каждый день';
  if (set.length == 5 && !set.contains('6') && !set.contains('7')) {
    return 'Будни';
  }
  if (set.length == 2 && set.contains('6') && set.contains('7')) {
    return 'Выходные';
  }
  return [
    for (var i = 1; i <= 7; i++)
      if (set.contains('$i')) _dayShort[i - 1],
  ].join(', ');
}

String actText(String a) => switch (a) {
  'off' => 'ВЫКЛ',
  'toggle' => 'ПЕРЕКЛ',
  _ => 'ВКЛ',
};

class TimersCard extends StatefulWidget {
  const TimersCard({
    super.key,
    required this.device,
    required this.cfg,
    required this.run,
  });

  final PumpDevice device;
  final Map<String, dynamic> cfg;
  final RunJob run;

  @override
  State<TimersCard> createState() => _TimersCardState();
}

class _TimersCardState extends State<TimersCard>
    with SingleTickerProviderStateMixin {
  late final TabController _tabs = TabController(
    length: 5,
    vsync: this,
    initialIndex: 1,
  );

  PumpDevice get d => widget.device;
  Map<String, dynamic> get c => widget.cfg;
  String get id => '${c['id']}';

  RModule? get live => d.rapture?.modules.where((m) => m.id == id).firstOrNull;

  /// What the timer switches, for the rows ("Насос: ВКЛ").
  String get what {
    final t = c['target'];
    for (final s in (d.preset?['signals'] as List? ?? const [])) {
      if (s is Map && s['id'] == t) return '${s['name'] ?? t}';
    }
    return '${c['name'] ?? id}';
  }

  @override
  void dispose() {
    _tabs.dispose();
    super.dispose();
  }

  Future<void> _set(Map<String, dynamic> params, String done) =>
      widget.run(() => d.moduleSet(id, params), done);

  Future<void> _cmd(String action, [Map<String, dynamic> args = const {}]) =>
      widget.run(
        () async =>
            d.command('mod', args: {'module': id, 'action': action, ...args}),
      );

  List<Map<String, dynamic>> get _events => [
    for (final e in (c['events'] as List? ?? const []))
      if (e is Map) e.cast<String, dynamic>(),
  ];

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final on = live?.outs['on'] == true;
    final problem = live?.problem ?? '';
    return SectionCard(
      title: '${c['name'] ?? 'Таймеры'}',
      icon: iconFor('${c['icon'] ?? 'timer'}', fallback: Icons.timer),
      trailing: Switch(
        value: on,
        onChanged: d.online ? (v) => _cmd(v ? 'on' : 'off') : null,
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (problem.isNotEmpty)
            Text(
              problem,
              style: t.textTheme.bodySmall?.copyWith(
                color: t.colorScheme.error,
              ),
            ),
          TabBar(
            controller: _tabs,
            isScrollable: true,
            tabAlignment: TabAlignment.start,
            tabs: const [
              Tab(icon: Icon(Icons.hourglass_bottom), text: 'Отсчёт'),
              Tab(icon: Icon(Icons.alarm), text: 'Расписание'),
              Tab(icon: Icon(Icons.autorenew), text: 'Цикл'),
              Tab(icon: Icon(Icons.shuffle), text: 'Случайно'),
              Tab(icon: Icon(Icons.timer_outlined), text: 'Импульс'),
            ],
          ),
          const SizedBox(height: 8),
          AnimatedBuilder(
            animation: _tabs,
            builder: (context, _) => switch (_tabs.index) {
              0 => _countdown(context),
              1 => _schedule(context),
              2 => _window(context, 'circulate', cycle: true),
              3 => _window(context, 'random', cycle: false),
              _ => _inching(context),
            },
          ),
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- schedule

  Widget _schedule(BuildContext context) {
    final t = Theme.of(context);
    final ev = _events;
    final order = [for (var i = 0; i < ev.length; i++) i]
      ..sort((a, b) => '${ev[a]['at']}'.compareTo('${ev[b]['at']}'));
    final next = live?.outs['next_event_min'];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (next is num && next > 0)
          Text(
            'Следующее событие через ${next >= 60 ? '${next ~/ 60} ч ' : ''}${next % 60} мин',
            style: t.textTheme.bodySmall,
          ),
        if (ev.isEmpty)
          Padding(
            padding: const EdgeInsets.symmetric(vertical: 12),
            child: Text(
              'Событий нет',
              style: t.textTheme.bodyMedium,
              textAlign: TextAlign.center,
            ),
          ),
        for (final i in order) ...[
          InkWell(
            onTap: () => _editEvent(i),
            child: Padding(
              padding: const EdgeInsets.symmetric(vertical: 8),
              child: Row(
                children: [
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          '${ev[i]['at']}',
                          style: t.textTheme.displaySmall?.copyWith(
                            fontWeight: FontWeight.w300,
                            color: ev[i]['enabled'] == false
                                ? t.disabledColor
                                : null,
                          ),
                        ),
                        Text(
                          daysText('${ev[i]['days'] ?? ''}'),
                          style: t.textTheme.bodySmall,
                        ),
                        Text(
                          '$what: ${actText('${ev[i]['action'] ?? 'on'}')}',
                          style: t.textTheme.bodySmall,
                        ),
                      ],
                    ),
                  ),
                  Switch(
                    value: ev[i]['enabled'] != false,
                    onChanged: d.online
                        ? (v) {
                            final l = [
                              for (final e in ev) {...e},
                            ];
                            l[i]['enabled'] = v;
                            _set({
                              'events': l,
                            }, v ? 'Событие включено' : 'Событие выключено');
                          }
                        : null,
                  ),
                ],
              ),
            ),
          ),
          const Divider(height: 1),
        ],
        const SizedBox(height: 8),
        Center(
          child: TextButton.icon(
            onPressed: d.online && ev.length < 16
                ? () => _editEvent(null)
                : null,
            icon: const Icon(Icons.add_circle_outline),
            label: const Text('Добавить'),
          ),
        ),
      ],
    );
  }

  Future<void> _editEvent(int? i) async {
    final ev = _events;
    final draft = i == null
        ? <String, dynamic>{
            'at': '08:00',
            'days': '1234567',
            'action': 'on',
            'enabled': true,
          }
        : {...ev[i]};
    final r = await showDialog<String>(
      context: context,
      builder: (_) => _EventDialog(draft: draft, what: what, isNew: i == null),
    );
    if (r == null) return;
    final l = [
      for (final e in ev) {...e},
    ];
    if (r == 'delete' && i != null) {
      l.removeAt(i);
    } else if (r == 'ok') {
      i == null ? l.add(draft) : l[i] = draft;
    } else {
      return;
    }
    await _set({'events': l}, r == 'delete' ? 'Событие удалено' : 'Сохранено');
  }

  // ---------------------------------------------------------------- countdown

  Widget _countdown(BuildContext context) {
    final t = Theme.of(context);
    final left = (live?.outs['countdown_s'] as num?)?.toInt() ?? 0;
    final todo = '${live?.info['countdown_do'] ?? 'off'}';
    if (left > 0) {
      final h = left ~/ 3600, m = left % 3600 ~/ 60, s = left % 60;
      return Column(
        children: [
          Text(
            '${h > 0 ? '$h:' : ''}${m.toString().padLeft(h > 0 ? 2 : 1, '0')}:${s.toString().padLeft(2, '0')}',
            style: t.textTheme.displayMedium?.copyWith(
              fontWeight: FontWeight.w300,
            ),
          ),
          Text('потом $what: ${actText(todo)}', style: t.textTheme.bodySmall),
          TextButton(
            onPressed: d.online
                ? () => _cmd('countdown', {'seconds': 0})
                : null,
            child: const Text('Отменить'),
          ),
        ],
      );
    }
    return _CountdownSetter(
      what: what,
      isOn: live?.outs['on'] == true,
      onStart: d.online
          ? (sec, act) => _cmd('countdown', {'seconds': sec, 'do': act})
          : null,
    );
  }

  // ---------------------------------------------------------------- cycle / random

  Widget _window(BuildContext context, String key, {required bool cycle}) {
    final t = Theme.of(context);
    final w = (c[key] as Map?)?.cast<String, dynamic>() ?? {};
    final editor = _WindowEditor(
      // Keyed by content: every status poll brings a new Map object, and an
      // identity hashCode would reset the editor (and the user's edits) each time.
      key: ValueKey('$key${jsonEncode(w)}'),
      value: w,
      cycle: cycle,
      hint: cycle
          ? 'Внутри окна: включено N минут, выключено M минут, по кругу.'
          : 'Внутри окна вкл/выкл в случайные моменты (примерно каждые 20 минут) — будто дома кто-то есть.',
      onSave: d.online
          ? (v) => _set({key: v}, cycle ? 'Цикл сохранён' : 'Сохранено')
          : null,
      style: t.textTheme.bodySmall,
    );
    if (!cycle || w['enabled'] != true) return editor;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _CycleClock(cfg: w, what: what),
        const Divider(height: 24),
        editor,
      ],
    );
  }

  Widget _inching(BuildContext context) {
    final w = (c['inching'] as Map?)?.cast<String, dynamic>() ?? {};
    return _InchingEditor(
      key: ValueKey('inch${jsonEncode(w)}'),
      value: w,
      onSave: d.online ? (v) => _set({'inching': v}, 'Импульс сохранён') : null,
    );
  }
}

// ==================================================================== dialogs / editors

Future<String?> _pickTime(BuildContext context, String cur) async {
  final p = cur.split(':');
  final t = await showTimePicker(
    context: context,
    initialTime: TimeOfDay(
      hour: int.tryParse(p[0]) ?? 8,
      minute: p.length > 1 ? int.tryParse(p[1]) ?? 0 : 0,
    ),
    builder: (context, child) => MediaQuery(
      data: MediaQuery.of(context).copyWith(alwaysUse24HourFormat: true),
      child: child!,
    ),
  );
  if (t == null) return null;
  return '${t.hour.toString().padLeft(2, '0')}:${t.minute.toString().padLeft(2, '0')}';
}

class _DaysPicker extends StatelessWidget {
  const _DaysPicker({required this.days, required this.onChanged});
  final String days;
  final ValueChanged<String> onChanged;

  @override
  Widget build(BuildContext context) {
    final set = {
      for (final c in (days.isEmpty ? '1234567' : days).split('')) c,
    };
    return Wrap(
      spacing: 4,
      runSpacing: 4,
      children: [
        for (var d = 1; d <= 7; d++)
          FilterChip(
            visualDensity: VisualDensity.compact,
            label: Text(_dayShort[d - 1]),
            selected: set.contains('$d'),
            onSelected: (on) {
              final s = {...set};
              on ? s.add('$d') : s.remove('$d');
              if (s.isEmpty) return;
              onChanged((s.toList()..sort()).join());
            },
          ),
      ],
    );
  }
}

class _EventDialog extends StatefulWidget {
  const _EventDialog({
    required this.draft,
    required this.what,
    required this.isNew,
  });
  final Map<String, dynamic> draft;
  final String what;
  final bool isNew;

  @override
  State<_EventDialog> createState() => _EventDialogState();
}

class _EventDialogState extends State<_EventDialog> {
  Map<String, dynamic> get e => widget.draft;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return AlertDialog(
      title: Text(widget.isNew ? 'Новое событие' : 'Событие'),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          InkWell(
            onTap: () async {
              final v = await _pickTime(context, '${e['at']}');
              if (v != null) setState(() => e['at'] = v);
            },
            child: Text(
              '${e['at']}',
              style: t.textTheme.displayMedium?.copyWith(
                fontWeight: FontWeight.w300,
              ),
            ),
          ),
          const SizedBox(height: 8),
          _DaysPicker(
            days: '${e['days'] ?? ''}',
            onChanged: (v) => setState(() => e['days'] = v),
          ),
          const SizedBox(height: 12),
          Text(widget.what, style: t.textTheme.labelMedium),
          SegmentedButton<String>(
            segments: const [
              ButtonSegment(value: 'on', label: Text('Вкл')),
              ButtonSegment(value: 'off', label: Text('Выкл')),
              ButtonSegment(value: 'toggle', label: Text('Перекл')),
            ],
            selected: {'${e['action'] ?? 'on'}'},
            onSelectionChanged: (v) => setState(() => e['action'] = v.first),
          ),
        ],
      ),
      actions: [
        if (!widget.isNew)
          TextButton(
            onPressed: () => Navigator.pop(context, 'delete'),
            child: const Text('Удалить'),
          ),
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: () => Navigator.pop(context, 'ok'),
          child: const Text('Сохранить'),
        ),
      ],
    );
  }
}

class _CountdownSetter extends StatefulWidget {
  const _CountdownSetter({
    required this.what,
    required this.isOn,
    required this.onStart,
  });
  final String what;
  final bool isOn;
  final void Function(int seconds, String act)? onStart;

  @override
  State<_CountdownSetter> createState() => _CountdownSetterState();
}

class _CountdownSetterState extends State<_CountdownSetter> {
  int _h = 0, _m = 30;
  late String _act = widget.isOn ? 'off' : 'on';

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    Widget wheel(int value, int max, String unit, ValueChanged<int> on) =>
        DropdownButton<int>(
          value: value,
          items: [
            for (var i = 0; i <= max; i++)
              DropdownMenuItem(value: i, child: Text('$i $unit')),
          ],
          onChanged: (v) => setState(() => on(v ?? 0)),
        );
    return Column(
      children: [
        Row(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            wheel(_h, 23, 'ч', (v) => _h = v),
            const SizedBox(width: 16),
            wheel(_m, 59, 'мин', (v) => _m = v),
          ],
        ),
        Wrap(
          spacing: 6,
          alignment: WrapAlignment.center,
          children: [
            for (final p in const [(0, 5), (0, 15), (0, 30), (1, 0), (2, 0)])
              ActionChip(
                label: Text(p.$1 > 0 ? '${p.$1} ч' : '${p.$2} мин'),
                onPressed: () => setState(() {
                  _h = p.$1;
                  _m = p.$2;
                }),
              ),
          ],
        ),
        const SizedBox(height: 8),
        Text('Потом ${widget.what}:', style: t.textTheme.labelMedium),
        SegmentedButton<String>(
          segments: const [
            ButtonSegment(value: 'on', label: Text('Вкл')),
            ButtonSegment(value: 'off', label: Text('Выкл')),
          ],
          selected: {_act},
          onSelectionChanged: (v) => setState(() => _act = v.first),
        ),
        const SizedBox(height: 8),
        FilledButton.icon(
          onPressed: widget.onStart == null || (_h == 0 && _m == 0)
              ? null
              : () => widget.onStart!(_h * 3600 + _m * 60, _act),
          icon: const Icon(Icons.play_arrow),
          label: const Text('Запустить'),
        ),
      ],
    );
  }
}

class _WindowEditor extends StatefulWidget {
  const _WindowEditor({
    super.key,
    required this.value,
    required this.cycle,
    required this.hint,
    required this.onSave,
    this.style,
  });
  final Map<String, dynamic> value;
  final bool cycle;
  final String hint;
  final void Function(Map<String, dynamic>)? onSave;
  final TextStyle? style;

  @override
  State<_WindowEditor> createState() => _WindowEditorState();
}

class _WindowEditorState extends State<_WindowEditor> {
  late final Map<String, dynamic> v = {
    'enabled': false,
    'from': '08:00',
    'to': '20:00',
    'days': '1234567',
    if (widget.cycle) ...{'on_min': 10, 'off_min': 50},
    ...widget.value,
  };
  bool _dirty = false;

  void _ch(VoidCallback f) => setState(() {
    f();
    _dirty = true;
  });

  @override
  Widget build(BuildContext context) {
    Widget time(String k, String label) => OutlinedButton(
      onPressed: () async {
        final r = await _pickTime(context, '${v[k]}');
        if (r != null) _ch(() => v[k] = r);
      },
      child: Text('$label ${v[k]}'),
    );
    Widget mins(String k, String label) => SizedBox(
      width: 140,
      child: TextFormField(
        initialValue: '${v[k]}',
        keyboardType: TextInputType.number,
        decoration: InputDecoration(
          labelText: label,
          suffixText: 'мин',
          isDense: true,
        ),
        onChanged: (x) => _ch(() => v[k] = int.tryParse(x) ?? v[k]),
      ),
    );
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(widget.hint, style: widget.style),
        SwitchListTile(
          contentPadding: EdgeInsets.zero,
          title: const Text('Включено'),
          value: v['enabled'] == true,
          onChanged: (x) => _ch(() => v['enabled'] = x),
        ),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [time('from', 'с'), time('to', 'до')],
        ),
        const SizedBox(height: 8),
        _DaysPicker(
          days: '${v['days']}',
          onChanged: (x) => _ch(() => v['days'] = x),
        ),
        if (widget.cycle) ...[
          const SizedBox(height: 8),
          Wrap(
            spacing: 12,
            runSpacing: 8,
            children: [
              mins('on_min', 'Включено'),
              mins('off_min', 'Выключено'),
            ],
          ),
        ],
        const SizedBox(height: 8),
        FilledButton(
          onPressed: _dirty && widget.onSave != null
              ? () => widget.onSave!(v)
              : null,
          child: const Text('Сохранить'),
        ),
      ],
    );
  }
}

/// Live countdown to the cycle's next switch, worked out from the saved
/// settings with the same rule as the firmware (mod_time.c, tm_tick):
/// minutes since the window start, on for on_min, off for off_min, around.
class _CycleClock extends StatefulWidget {
  const _CycleClock({required this.cfg, required this.what});
  final Map<String, dynamic> cfg;
  final String what;

  @override
  State<_CycleClock> createState() => _CycleClockState();
}

class _CycleClockState extends State<_CycleClock> {
  late final Timer _tick;

  @override
  void initState() {
    super.initState();
    _tick = Timer.periodic(const Duration(seconds: 1), (_) => setState(() {}));
  }

  @override
  void dispose() {
    _tick.cancel();
    super.dispose();
  }

  static int _hhmm(Object? s, int def) {
    final p = '${s ?? ''}'.split(':');
    final h = int.tryParse(p[0]), m = p.length > 1 ? int.tryParse(p[1]) : null;
    if (h == null || m == null) return def;
    return h * 60 + m;
  }

  /// Is the output wanted on at minute [now] (0..1439) of weekday [wd] (1 = Mon)?
  /// Returns (inside window, on).
  (bool, bool) _want(int now, int wd) {
    final c = widget.cfg;
    final from = _hhmm(c['from'], 480), to = _hhmm(c['to'], 1200);
    final days = '${c['days'] ?? ''}';
    bool day(int d) => days.isEmpty || days.contains('$d');
    final yd = wd == 1 ? 7 : wd - 1;
    final inside = from <= to
        ? now >= from && now < to && day(wd)
        : (now >= from && day(wd)) || (now < to && day(yd));
    final on = ((c['on_min'] as num?)?.toInt() ?? 10).clamp(1, 100000);
    final off = ((c['off_min'] as num?)?.toInt() ?? 50).clamp(1, 100000);
    final since = ((now - from) % 1440 + 1440) % 1440;
    return (inside, inside && since % (on + off) < on);
  }

  (bool, bool) _at(DateTime t) => _want(t.hour * 60 + t.minute, t.weekday);

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final now = DateTime.now();
    final (inside, on) = _at(now);
    // next minute where the wanted state changes (a week ahead at most)
    final start = DateTime(now.year, now.month, now.day, now.hour, now.minute);
    DateTime? next;
    var nextOn = false;
    for (var i = 1; i <= 8 * 1440; i++) {
      final m = start.add(Duration(minutes: i));
      final w = _at(m);
      if (w.$2 != on) {
        next = m;
        nextOn = w.$2;
        break;
      }
    }
    if (next == null) {
      return Text(
        'Цикл не переключится в ближайшую неделю (проверьте дни и окно).',
        style: t.textTheme.bodySmall,
      );
    }
    final left = next.difference(now).inSeconds.clamp(0, 1 << 30);
    final h = left ~/ 3600, m = left % 3600 ~/ 60, s = left % 60;
    final clock =
        '${h > 0 ? '$h:' : ''}${m.toString().padLeft(h > 0 ? 2 : 1, '0')}:${s.toString().padLeft(2, '0')}';
    final hm =
        '${next.hour.toString().padLeft(2, '0')}:${next.minute.toString().padLeft(2, '0')}';
    return Column(
      children: [
        Text(
          inside ? 'Сейчас: ${on ? 'ВКЛ' : 'ВЫКЛ'}' : 'Окно закрыто',
          style: t.textTheme.labelMedium,
        ),
        Text(
          clock,
          style: t.textTheme.displayMedium?.copyWith(
            fontWeight: FontWeight.w300,
          ),
        ),
        Text(
          'потом ${widget.what}: ${nextOn ? 'ВКЛ' : 'ВЫКЛ'} (в $hm)',
          style: t.textTheme.bodySmall,
        ),
      ],
    );
  }
}

class _InchingEditor extends StatefulWidget {
  const _InchingEditor({super.key, required this.value, required this.onSave});
  final Map<String, dynamic> value;
  final void Function(Map<String, dynamic>)? onSave;

  @override
  State<_InchingEditor> createState() => _InchingEditorState();
}

class _InchingEditorState extends State<_InchingEditor> {
  late final Map<String, dynamic> v = {
    'enabled': false,
    'seconds': 5,
    ...widget.value,
  };
  bool _dirty = false;

  @override
  Widget build(BuildContext context) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(
          'После каждого включения выход сам выключится через заданное время: звонок, '
          'открыть замок, подкачать воду.',
          style: Theme.of(context).textTheme.bodySmall,
        ),
        SwitchListTile(
          contentPadding: EdgeInsets.zero,
          title: const Text('Включено'),
          value: v['enabled'] == true,
          onChanged: (x) => setState(() {
            v['enabled'] = x;
            _dirty = true;
          }),
        ),
        SizedBox(
          width: 160,
          child: TextFormField(
            initialValue: '${v['seconds']}',
            keyboardType: const TextInputType.numberWithOptions(decimal: true),
            decoration: const InputDecoration(
              labelText: 'Через',
              suffixText: 'с',
              isDense: true,
            ),
            onChanged: (x) => setState(() {
              v['seconds'] =
                  num.tryParse(x.replaceAll(',', '.')) ?? v['seconds'];
              _dirty = true;
            }),
          ),
        ),
        const SizedBox(height: 8),
        FilledButton(
          onPressed: _dirty && widget.onSave != null
              ? () => widget.onSave!(v)
              : null,
          child: const Text('Сохранить'),
        ),
      ],
    );
  }
}
