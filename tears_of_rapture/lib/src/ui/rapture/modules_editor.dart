import 'package:flutter/material.dart';

import '../../rapture_models.dart';
import 'icons.dart';

/// Everything a module form needs to know about the rest of the preset.
class ModContext {
  ModContext({
    required this.catalog,
    required this.hw,
    required this.pins,
    required this.signals,
    required this.modules,
    required this.usedGpios,
    required this.boards,
    required this.selfId,
  });

  final List<ModType> catalog;
  final RaptureHw? hw;
  final List<Map<String, dynamic>> pins;
  final List<Map<String, dynamic>> signals;
  final List<Map<String, dynamic>> modules;

  /// GPIO -> who uses it (pins of the preset, other modules).
  final Map<int, String> usedGpios;

  /// Other boards the app knows: id, name, their signal ids and names.
  final List<
    ({String id, String name, List<({String id, String name})> signals})
  >
  boards;
  final String selfId;

  ModType? type(String t) => catalog.where((m) => m.type == t).firstOrNull;
}

// ------------------------------------------------------------------ nested keys "a.b"

dynamic getKey(Map<String, dynamic> m, String key) {
  final parts = key.split('.');
  dynamic cur = m;
  for (final p in parts) {
    if (cur is! Map) return null;
    cur = cur[p];
  }
  return cur;
}

void setKey(Map<String, dynamic> m, String key, dynamic v) {
  final parts = key.split('.');
  Map cur = m;
  for (var i = 0; i < parts.length - 1; i++) {
    cur =
        (cur[parts[i]] is Map
                ? cur[parts[i]]
                : (cur[parts[i]] = <String, dynamic>{}))
            as Map;
  }
  if (v == null) {
    cur.remove(parts.last);
  } else {
    cur[parts.last] = v;
  }
}

// ------------------------------------------------------------------ type picker

/// Lets the user choose a module type, grouped, with what it is for.
Future<ModType?> pickModuleType(BuildContext context, List<ModType> catalog) =>
    showDialog<ModType>(
      context: context,
      builder: (_) => _TypePicker(catalog: catalog),
    );

class _TypePicker extends StatefulWidget {
  const _TypePicker({required this.catalog});
  final List<ModType> catalog;

  @override
  State<_TypePicker> createState() => _TypePickerState();
}

class _TypePickerState extends State<_TypePicker> {
  String _q = '';

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final q = _q.toLowerCase();
    final shown = [
      for (final m in widget.catalog)
        if (q.isEmpty ||
            m.name.toLowerCase().contains(q) ||
            m.desc.toLowerCase().contains(q) ||
            m.type.contains(q))
          m,
    ];
    final groups = <String, List<ModType>>{};
    for (final m in shown) {
      (groups[m.group] ??= []).add(m);
    }
    final order = [
      ...modGroups.keys.where(groups.containsKey),
      ...groups.keys.where((g) => !modGroups.containsKey(g)),
    ];
    return AlertDialog(
      title: const Text('Добавить модуль'),
      content: SizedBox(
        width: 560,
        height: 560,
        child: Column(
          children: [
            TextField(
              decoration: const InputDecoration(
                prefixIcon: Icon(Icons.search),
                hintText: 'Поиск: температура, реле, пульт, расписание…',
                isDense: true,
              ),
              onChanged: (v) => setState(() => _q = v),
            ),
            const SizedBox(height: 8),
            Expanded(
              child: ListView(
                children: [
                  for (final g in order) ...[
                    Padding(
                      padding: const EdgeInsets.only(top: 12, bottom: 4),
                      child: Text(
                        modGroups[g] ?? g,
                        style: t.textTheme.titleSmall?.copyWith(
                          color: t.colorScheme.primary,
                        ),
                      ),
                    ),
                    for (final m in groups[g]!)
                      ListTile(
                        dense: true,
                        contentPadding: EdgeInsets.zero,
                        leading: Icon(
                          iconFor(m.icon, fallback: Icons.extension),
                        ),
                        title: Text(m.name),
                        subtitle: Text(
                          m.desc,
                          maxLines: 3,
                          overflow: TextOverflow.ellipsis,
                        ),
                        onTap: () => Navigator.pop(context, m),
                      ),
                  ],
                  if (shown.isEmpty)
                    Padding(
                      padding: const EdgeInsets.all(16),
                      child: Text(
                        widget.catalog.isEmpty
                            ? 'Прошивка на плате не знает модулей: обновите rapture.'
                            : 'Ничего не нашлось',
                      ),
                    ),
                ],
              ),
            ),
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

// ------------------------------------------------------------------ module dialog

/// Edits one module entry of the preset, the form comes from its type.
class ModuleDialog extends StatefulWidget {
  const ModuleDialog({
    super.key,
    required this.draft,
    required this.type,
    required this.ctx,
  });

  final Map<String, dynamic> draft;
  final ModType type;
  final ModContext ctx;

  @override
  State<ModuleDialog> createState() => _ModuleDialogState();
}

class _ModuleDialogState extends State<ModuleDialog> {
  Map<String, dynamic> get m => widget.draft;
  ModContext get ctx => widget.ctx;
  bool _help = false;

  @override
  void initState() {
    super.initState();
    _defaults();
  }

  @override
  void didUpdateWidget(ModuleDialog old) {
    super.didUpdateWidget(old);
    if (!identical(old.draft, widget.draft)) _defaults();
  }

  /// Defaults in, so the board gets what the form shows.
  void _defaults() {
    for (final p in widget.type.params) {
      if (getKey(m, p.key) == null && p.def != null) setKey(m, p.key, p.def);
    }
  }

  void _set(String k, dynamic v) => setState(() => setKey(m, k, v));

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final ty = widget.type;
    return AlertDialog(
      title: Row(
        children: [
          Icon(iconFor(ty.icon, fallback: Icons.extension)),
          const SizedBox(width: 8),
          Expanded(child: Text(ty.name)),
        ],
      ),
      content: SizedBox(
        width: 540,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              if (ty.desc.isNotEmpty || ty.wiring.isNotEmpty)
                InkWell(
                  onTap: () => setState(() => _help = !_help),
                  child: Container(
                    width: double.infinity,
                    padding: const EdgeInsets.all(10),
                    decoration: BoxDecoration(
                      color: t.colorScheme.secondaryContainer.withValues(
                        alpha: 0.4,
                      ),
                      borderRadius: BorderRadius.circular(8),
                    ),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          ty.desc,
                          maxLines: _help ? null : 2,
                          overflow: _help ? null : TextOverflow.ellipsis,
                          style: t.textTheme.bodySmall,
                        ),
                        if (_help && ty.wiring.isNotEmpty) ...[
                          const SizedBox(height: 6),
                          Text('Подключение', style: t.textTheme.labelMedium),
                          Text(ty.wiring, style: t.textTheme.bodySmall),
                        ],
                        if (!_help)
                          Text(
                            'подробнее и схема подключения…',
                            style: t.textTheme.labelSmall?.copyWith(
                              color: t.colorScheme.primary,
                            ),
                          ),
                      ],
                    ),
                  ),
                ),
              Row(
                children: [
                  IconButton.filledTonal(
                    tooltip: 'Иконка',
                    icon: Icon(
                      iconFor(
                        '${m['icon'] ?? ty.icon}',
                        fallback: Icons.extension,
                      ),
                    ),
                    onPressed: () async {
                      final i = await pickIcon(context, '${m['icon'] ?? ''}');
                      if (i != null) _set('icon', i.isEmpty ? null : i);
                    },
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: TextFormField(
                      initialValue: '${m['name'] ?? ''}',
                      maxLength: 31,
                      decoration: const InputDecoration(labelText: 'Название'),
                      onChanged: (v) => _set('name', v),
                    ),
                  ),
                  const SizedBox(width: 12),
                  SizedBox(
                    width: 120,
                    child: TextFormField(
                      initialValue: '${m['id'] ?? ''}',
                      maxLength: 15,
                      decoration: const InputDecoration(labelText: 'ID'),
                      onChanged: (v) => _set('id', v.trim()),
                    ),
                  ),
                ],
              ),
              for (final p in ty.params) _param(context, p),
              if (ty.outs.isNotEmpty) ...[
                const Divider(height: 24),
                Text(
                  'Выходы (их берут сигналы: «Из модуля»)',
                  style: t.textTheme.titleSmall,
                ),
                const SizedBox(height: 4),
                Wrap(
                  spacing: 6,
                  runSpacing: 4,
                  children: [
                    for (final o in ty.outs)
                      Chip(
                        visualDensity: VisualDensity.compact,
                        avatar: Icon(
                          o.value ? Icons.numbers : Icons.toggle_on,
                          size: 16,
                        ),
                        label: Text(o.label),
                      ),
                  ],
                ),
              ],
            ],
          ),
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context, false),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: '${m['id'] ?? ''}'.isEmpty
              ? null
              : () => Navigator.pop(context, true),
          child: const Text('Готово'),
        ),
      ],
    );
  }

  // ---------------------------------------------------------------- one parameter

  InputDecoration _dec(ModParam p, {String? hint}) => InputDecoration(
    labelText: p.label,
    suffixText: p.unit.isEmpty ? null : p.unit,
    helperText: p.help.isEmpty ? hint : p.help,
    helperMaxLines: 3,
    isDense: true,
  );

  Widget _param(BuildContext context, ModParam p) {
    final v = getKey(m, p.key);
    Widget w;
    switch (p.kind) {
      case 'bool':
        w = SwitchListTile(
          contentPadding: EdgeInsets.zero,
          dense: true,
          title: Text(p.label),
          subtitle: p.help.isEmpty ? null : Text(p.help),
          value: v == true,
          onChanged: (x) => _set(p.key, x),
        );
      case 'enum':
        w = DropdownButtonFormField<String>(
          initialValue: p.options.any((o) => '${o.value}' == '$v')
              ? '$v'
              : null,
          isExpanded: true,
          decoration: _dec(p),
          items: [
            for (final o in p.options)
              DropdownMenuItem(value: '${o.value}', child: Text(o.label)),
          ],
          onChanged: (x) =>
              _set(p.key, p.options.firstWhere((o) => '${o.value}' == x).value),
        );
      case 'int' || 'float':
        w = TextFormField(
          initialValue: v == null ? '' : '$v',
          keyboardType: const TextInputType.numberWithOptions(
            decimal: true,
            signed: true,
          ),
          decoration: _dec(p),
          onChanged: (x) {
            final s = x.replaceAll(',', '.').trim();
            _set(
              p.key,
              s.isEmpty
                  ? null
                  : (p.kind == 'int'
                        ? int.tryParse(s) ?? num.tryParse(s)?.round()
                        : num.tryParse(s)),
            );
          },
        );
      case 'text':
        w = TextFormField(
          initialValue: v == null ? '' : '$v',
          decoration: _dec(p),
          onChanged: (x) => _set(p.key, x),
        );
      case 'time':
        w = TextFormField(
          key: ValueKey('t${p.key}$v'),
          initialValue: v == null ? '' : '$v',
          decoration: _dec(p, hint: 'ЧЧ:ММ'),
          onChanged: (x) => _set(p.key, x.trim()),
        );
      case 'signal':
        w = _signalPicker(p, v);
      case 'signals':
        w = _signalsPicker(p, v);
      case 'module':
        final opts = [
          for (final o in ctx.modules)
            if (o['id'] != m['id'] &&
                (p.filter.isEmpty || o['type'] == p.filter))
              o,
        ];
        w = DropdownButtonFormField<String>(
          initialValue: opts.any((o) => o['id'] == v) ? v as String : null,
          isExpanded: true,
          decoration: _dec(p),
          items: [
            const DropdownMenuItem(value: '', child: Text('— нет —')),
            for (final o in opts)
              DropdownMenuItem(
                value: '${o['id']}',
                child: Text('${o['name'] ?? o['id']}'),
              ),
          ],
          onChanged: (x) => _set(p.key, x == null || x.isEmpty ? null : x),
        );
      case 'target':
        final opts = <(String, String)>[
          for (final o in ctx.modules)
            if (o['type'] == 'channel')
              ('${o['id']}', 'канал «${o['name'] ?? o['id']}»'),
          for (final s in ctx.signals)
            if ((s['src'] as Map?)?['type'] == null ||
                (s['src'] as Map?)?['type'] == 'manual')
              ('${s['id']}', 'сигнал «${s['name'] ?? s['id']}»'),
        ];
        w = DropdownButtonFormField<String>(
          initialValue: opts.any((o) => o.$1 == v) ? v as String : null,
          isExpanded: true,
          decoration: _dec(p),
          items: [
            for (final o in opts)
              DropdownMenuItem(value: o.$1, child: Text(o.$2)),
          ],
          onChanged: (x) => _set(p.key, x),
        );
      case 'gpio':
        w = _gpioPicker(p, v);
      case 'gpios':
        w = _gpiosPicker(p, v);
      case 'uart':
        final uarts = [
          for (final pin in ctx.pins)
            if (pin['type'] == 'uart') pin,
        ];
        int first(Map pin) =>
            (pin['gpio'] is List ? (pin['gpio'] as List).first : pin['gpio'])
                as int;
        w = uarts.isEmpty
            ? Text(
                '${p.label}: сначала добавьте пин «UART» (TX + RX).',
                style: TextStyle(color: Theme.of(context).colorScheme.error),
              )
            : DropdownButtonFormField<int>(
                initialValue: uarts.any((u) => first(u) == v) ? v as int : null,
                isExpanded: true,
                decoration: _dec(p),
                items: [
                  for (final u in uarts)
                    DropdownMenuItem(
                      value: first(u),
                      child: Text(
                        '${u['label'] ?? 'UART'} · TX GPIO${first(u)}${u['mode'] == 'rs485' ? ' · RS-485' : ''}',
                      ),
                    ),
                ],
                onChanged: (x) => _set(p.key, x),
              );
      case 'schedule':
        w = _ScheduleEditor(
          entries: v is List
              ? v
              : (m[p.key] = <dynamic>[
                  {'on': '08:00', 'off': '20:00', 'days': '1234567'},
                ]),
          onChanged: () => setState(() {}),
        );
      case 'events' || 'window' || 'inching':
        // edited live in the "Таймеры" card on the board page
        if (p.key != 'events') return const SizedBox.shrink();
        w = Text(
          'Расписание, отсчёт, цикл, «случайно» и импульс настраиваются в карточке '
          '«Таймеры» на странице платы, после применения пресета.',
          style: Theme.of(context).textTheme.bodySmall,
        );
      case 'board':
        w = _boardPicker(p, v);
      case 'remote_signal':
        w = _remoteSignalPicker(p, v);
      default:
        w = TextFormField(
          initialValue: v == null ? '' : '$v',
          decoration: _dec(p),
          onChanged: (x) => _set(p.key, x),
        );
    }
    return Padding(padding: const EdgeInsets.only(top: 6), child: w);
  }

  Widget _signalPicker(ModParam p, dynamic v) {
    final opts = [
      for (final s in ctx.signals)
        if (p.filter.isEmpty || (p.filter == 'value') == (s['kind'] == 'value'))
          s,
    ];
    return DropdownButtonFormField<String>(
      initialValue: opts.any((s) => s['id'] == v) ? v as String : '',
      isExpanded: true,
      decoration: _dec(p),
      items: [
        const DropdownMenuItem(value: '', child: Text('— нет —')),
        for (final s in opts)
          DropdownMenuItem(
            value: '${s['id']}',
            child: Text(
              '${s['name'] ?? s['id']} (${s['kind'] == 'value' ? 'число' : 'вкл/выкл'})',
            ),
          ),
      ],
      onChanged: (x) => _set(p.key, x == null || x.isEmpty ? null : x),
    );
  }

  Widget _signalsPicker(ModParam p, dynamic v) {
    final chosen = [for (final x in (v is List ? v : const [])) '$x'];
    final opts = [
      for (final s in ctx.signals)
        if (p.filter.isEmpty || (p.filter == 'value') == (s['kind'] == 'value'))
          s,
    ];
    return InputDecorator(
      decoration: _dec(p, hint: 'по порядку нажатия'),
      child: Wrap(
        spacing: 6,
        runSpacing: 4,
        children: [
          for (final s in opts)
            FilterChip(
              label: Text(
                chosen.contains(s['id'])
                    ? '${chosen.indexOf('${s['id']}') + 1}. ${s['name'] ?? s['id']}'
                    : '${s['name'] ?? s['id']}',
              ),
              selected: chosen.contains(s['id']),
              onSelected: (on) {
                final l = [...chosen];
                on ? l.add('${s['id']}') : l.remove('${s['id']}');
                _set(p.key, l);
              },
            ),
          if (opts.isEmpty) const Text('Сигналов подходящего вида нет'),
        ],
      ),
    );
  }

  List<int> _role(String role) {
    final hw = ctx.hw;
    final r = role.isEmpty ? 'in' : role;
    return hw?.role(r) ?? [for (var i = 1; i <= 21; i++) i];
  }

  String _gpioLabel(int g) {
    final bp = ctx.hw?.map.pin(g);
    final tags = [
      if (bp?.adc == 1) 'ADC1',
      if (bp?.adc == 2) 'ADC2',
      if (bp?.rtc == true) 'RTC',
      if (g >= 1 && g <= 14 && (ctx.hw?.role('touch').contains(g) ?? true))
        'touch',
      if (bp?.note != null) bp!.note!,
    ];
    return 'GPIO$g${tags.isEmpty ? '' : ' · ${tags.join(' ')}'}${ctx.usedGpios.containsKey(g) ? ' — ${ctx.usedGpios[g]}' : ''}';
  }

  Widget _gpioPicker(ModParam p, dynamic v) {
    final role = _role(p.role);
    final cur = v is num ? v.toInt() : null;
    return DropdownButtonFormField<int>(
      // -1 = not wired: GPIO0 is a real choice (ESP32: the LCD's E pin)
      initialValue: cur != null && role.contains(cur) ? cur : -1,
      isExpanded: true,
      decoration: _dec(p),
      items: [
        const DropdownMenuItem(value: -1, child: Text('— не подключено —')),
        for (final g in role)
          DropdownMenuItem(
            value: g,
            enabled: !ctx.usedGpios.containsKey(g) || g == cur,
            child: Text(
              _gpioLabel(g),
              overflow: TextOverflow.ellipsis,
              style: ctx.usedGpios.containsKey(g) && g != cur
                  ? const TextStyle(color: Colors.grey)
                  : null,
            ),
          ),
      ],
      onChanged: (x) => _set(p.key, x == null || x < 0 ? null : x),
    );
  }

  Widget _gpiosPicker(ModParam p, dynamic v) {
    final chosen = [
      for (final x in (v is List ? v : const [])) (x as num).toInt(),
    ];
    final other = <int>{
      for (final e in ctx.usedGpios.entries) e.key,
      // GPIOs of the module's other lists
      for (final q in widget.type.params)
        if (q.kind == 'gpios' && q.key != p.key)
          for (final x
              in (getKey(m, q.key) is List
                  ? getKey(m, q.key) as List
                  : const []))
            (x as num).toInt(),
    };
    return InputDecorator(
      decoration: _dec(p, hint: 'по порядку нажатия'),
      child: Wrap(
        spacing: 6,
        runSpacing: 4,
        children: [
          for (final g in _role(p.role))
            FilterChip(
              label: Text(
                chosen.contains(g)
                    ? '${chosen.indexOf(g) + 1}: GPIO$g'
                    : 'GPIO$g',
              ),
              selected: chosen.contains(g),
              onSelected: other.contains(g) && !chosen.contains(g)
                  ? null
                  : (on) {
                      final l = [...chosen];
                      on ? l.add(g) : l.remove(g);
                      _set(p.key, l);
                    },
            ),
        ],
      ),
    );
  }

  Widget _boardPicker(ModParam p, dynamic v) {
    final boards = [
      for (final b in ctx.boards)
        if (b.id != ctx.selfId) b,
    ];
    final known = boards.any((b) => b.id == v);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        DropdownButtonFormField<String>(
          initialValue: known ? v as String : '',
          isExpanded: true,
          decoration: _dec(p),
          items: [
            const DropdownMenuItem(value: '', child: Text('— выбрать —')),
            for (final b in boards)
              DropdownMenuItem(value: b.id, child: Text('${b.name} (${b.id})')),
          ],
          onChanged: (x) => _set(p.key, x == null || x.isEmpty ? null : x),
        ),
        if (!known)
          TextFormField(
            initialValue: v is String ? v : '',
            decoration: const InputDecoration(
              labelText: '…или ID вручную (tor-xxxxxx)',
              isDense: true,
            ),
            onChanged: (x) => _set(p.key, x.trim().isEmpty ? null : x.trim()),
          ),
      ],
    );
  }

  Widget _remoteSignalPicker(ModParam p, dynamic v) {
    final board = ctx.boards.where((b) => b.id == m['board']).firstOrNull;
    final sigs = board?.signals ?? const [];
    if (sigs.isEmpty) {
      return TextFormField(
        initialValue: v is String ? v : '',
        decoration: _dec(
          p,
          hint: 'ID сигнала на той плате (видно в её конструкторе)',
        ),
        onChanged: (x) => _set(p.key, x.trim()),
      );
    }
    return DropdownButtonFormField<String>(
      initialValue: sigs.any((s) => s.id == v) ? v as String : null,
      isExpanded: true,
      decoration: _dec(p),
      items: [
        for (final s in sigs)
          DropdownMenuItem(value: s.id, child: Text('${s.name} (${s.id})')),
      ],
      onChanged: (x) => _set(p.key, x),
    );
  }
}

// ------------------------------------------------------------------ schedule entries

class _ScheduleEditor extends StatelessWidget {
  const _ScheduleEditor({required this.entries, required this.onChanged});

  final List entries;
  final VoidCallback onChanged;

  static const _days = ['Пн', 'Вт', 'Ср', 'Чт', 'Пт', 'Сб', 'Вс'];

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Expanded(
              child: Text('Окна времени', style: t.textTheme.titleSmall),
            ),
            TextButton.icon(
              onPressed: entries.length >= 8
                  ? null
                  : () {
                      entries.add(<String, dynamic>{
                        'on': '08:00',
                        'off': '09:00',
                        'days': '1234567',
                      });
                      onChanged();
                    },
              icon: const Icon(Icons.add),
              label: const Text('Окно'),
            ),
          ],
        ),
        for (var i = 0; i < entries.length; i++) _entry(context, i),
        Text(
          'Пустое «выкл» = короткий импульс в минуту «вкл» (секунды задаются). Окно может идти через полночь.',
          style: t.textTheme.bodySmall,
        ),
      ],
    );
  }

  Widget _entry(BuildContext context, int i) {
    final e = (entries[i] as Map).cast<String, dynamic>();
    entries[i] = e;
    final days = '${e['days'] ?? '1234567'}';
    final pulse = '${e['off'] ?? ''}'.isEmpty;
    return Card(
      margin: const EdgeInsets.symmetric(vertical: 4),
      child: Padding(
        padding: const EdgeInsets.all(8),
        child: Column(
          children: [
            Row(
              children: [
                Expanded(
                  child: TextFormField(
                    initialValue: '${e['on'] ?? ''}',
                    decoration: const InputDecoration(
                      labelText: 'Вкл',
                      hintText: 'ЧЧ:ММ',
                      isDense: true,
                    ),
                    onChanged: (v) {
                      e['on'] = v.trim();
                      onChanged();
                    },
                  ),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: TextFormField(
                    initialValue: '${e['off'] ?? ''}',
                    decoration: const InputDecoration(
                      labelText: 'Выкл (пусто = импульс)',
                      isDense: true,
                    ),
                    onChanged: (v) {
                      e['off'] = v.trim();
                      onChanged();
                    },
                  ),
                ),
                if (pulse) ...[
                  const SizedBox(width: 8),
                  SizedBox(
                    width: 90,
                    child: TextFormField(
                      initialValue: '${e['pulse_s'] ?? 60}',
                      keyboardType: TextInputType.number,
                      decoration: const InputDecoration(
                        labelText: 'на, с',
                        isDense: true,
                      ),
                      onChanged: (v) {
                        e['pulse_s'] = int.tryParse(v) ?? 60;
                        onChanged();
                      },
                    ),
                  ),
                ],
                IconButton(
                  icon: const Icon(Icons.delete_outline),
                  onPressed: () {
                    entries.removeAt(i);
                    onChanged();
                  },
                ),
              ],
            ),
            Wrap(
              spacing: 4,
              children: [
                for (var d = 1; d <= 7; d++)
                  FilterChip(
                    visualDensity: VisualDensity.compact,
                    label: Text(_days[d - 1]),
                    selected: days.contains('$d'),
                    onSelected: (on) {
                      final set = {for (final c in days.split('')) c};
                      on ? set.add('$d') : set.remove('$d');
                      e['days'] = (set.toList()..sort()).join();
                      onChanged();
                    },
                  ),
              ],
            ),
          ],
        ),
      ),
    );
  }
}
