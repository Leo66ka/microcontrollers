import 'dart:convert';
import 'dart:io';

import 'package:file_selector/file_selector.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../../device.dart';
import '../../rapture_models.dart';
import '../widgets.dart';
import '../zap_view.dart' show RunJob;
import 'color_picker.dart';
import 'fx_editor.dart';
import 'icons.dart';
import 'preset_templates.dart';

Map<String, dynamic> _deep(Map m) =>
    jsonDecode(jsonEncode(m)) as Map<String, dynamic>;

List<int> gpiosOf(Map p) {
  final g = p['gpio'];
  if (g is num) return [g.toInt()];
  if (g is List) {
    return [
      for (final x in g)
        if (x is num) x.toInt(),
    ];
  }
  return const [];
}

/// The board's whole setup: pins, signals with their outputs, images.
class PresetEditorCard extends StatefulWidget {
  const PresetEditorCard({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunJob run;

  @override
  State<PresetEditorCard> createState() => _PresetEditorCardState();
}

class _PresetEditorCardState extends State<PresetEditorCard> {
  PumpDevice get d => widget.device;
  Map<String, dynamic>? _p; // draft
  Map<String, dynamic>? _base; // what the draft was made from
  bool _dirty = false;

  void _load() {
    final src = d.preset;
    if (src == null) return;
    _base = src;
    _p = _deep(src);
    _dirty = false;
  }

  void _touch(VoidCallback f) => setState(() {
    f();
    _dirty = true;
  });

  List<Map<String, dynamic>> get _pins => [
    for (final e in (_p!['pins'] as List? ?? const []))
      if (e is Map) e.cast<String, dynamic>(),
  ];
  List<Map<String, dynamic>> get _signals => [
    for (final e in (_p!['signals'] as List? ?? const []))
      if (e is Map) e.cast<String, dynamic>(),
  ];
  List<Map<String, dynamic>> get _images => [
    for (final e in (_p!['images'] as List? ?? const []))
      if (e is Map) e.cast<String, dynamic>(),
  ];

  Future<void> _apply() => widget.run(() async {
    await d.setPreset(_p!);
    if (mounted) setState(_load);
  }, 'Пресет применён: плата перенастроена');

  // ---------------------------------------------------------------- import / export

  Future<void> _export() async {
    final txt = const JsonEncoder.withIndent('  ').convert(_p);
    final loc = await getSaveLocation(
      suggestedName:
          '${(_p!['name'] ?? 'preset').toString().replaceAll(' ', '_')}.json',
      acceptedTypeGroups: const [
        XTypeGroup(label: 'Пресет', extensions: ['json']),
      ],
    );
    if (loc == null) {
      await Clipboard.setData(ClipboardData(text: txt));
      if (mounted) showInfo(context, 'Пресет скопирован в буфер обмена');
      return;
    }
    await File(loc.path).writeAsString(txt);
    if (mounted) showInfo(context, 'Сохранено: ${loc.path}');
  }

  Future<void> _import() async {
    final f = await openFile(
      acceptedTypeGroups: const [
        XTypeGroup(label: 'Пресет', extensions: ['json']),
      ],
    );
    if (f == null) return;
    try {
      final j = jsonDecode(await f.readAsString());
      if (j is! Map) throw const FormatException('это не пресет');
      _touch(() => _p = _deep(j));
    } catch (e) {
      if (mounted) showError(context, e);
    }
  }

  // ---------------------------------------------------------------- UI

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    if (d.preset == null) {
      return const SectionCard(
        title: 'Конструктор',
        icon: Icons.construction,
        child: LinearProgressIndicator(),
      );
    }
    if (_p == null || (!_dirty && !identical(_base, d.preset))) _load();
    final pins = _pins, signals = _signals, images = _images;
    return SectionCard(
      title: 'Конструктор',
      icon: Icons.construction,
      trailing: PopupMenuButton<String>(
        tooltip: 'Шаблоны, импорт, экспорт',
        onSelected: (v) async {
          if (v == 'export') return _export();
          if (v == 'import') return _import();
          final tpl = presetTemplates(d.info?.chipTarget ?? 'esp32s2')[v];
          if (tpl != null) _touch(() => _p = _deep(tpl));
        },
        itemBuilder: (_) => [
          for (final k in presetTemplates('esp32s2').keys)
            PopupMenuItem(value: k, child: Text('Шаблон: $k')),
          const PopupMenuDivider(),
          const PopupMenuItem(
            value: 'import',
            child: Text('Открыть пресет из файла…'),
          ),
          const PopupMenuItem(
            value: 'export',
            child: Text('Сохранить пресет в файл…'),
          ),
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          TextFormField(
            key: ValueKey('pname-${_p!['name']}-${identical(_base, d.preset)}'),
            initialValue: '${_p!['name'] ?? ''}',
            decoration: const InputDecoration(
              labelText: 'Название пресета',
              isDense: true,
            ),
            onChanged: (v) => _touch(() => _p!['name'] = v),
          ),
          const SizedBox(height: 12),
          _section('Пины', Icons.memory, () => _editPin(null)),
          if (pins.isEmpty) Text('Пинов нет', style: t.textTheme.bodySmall),
          for (var i = 0; i < pins.length; i++)
            ListTile(
              dense: true,
              contentPadding: EdgeInsets.zero,
              leading: Icon(_pinIcon('${pins[i]['type']}')),
              title: Text(
                '${pins[i]['label']?.toString().isNotEmpty == true ? pins[i]['label'] : pinTypes[pins[i]['type']] ?? pins[i]['type']}',
              ),
              subtitle: Text(_pinSummary(pins[i])),
              trailing: IconButton(
                icon: const Icon(Icons.delete_outline),
                onPressed: () =>
                    _touch(() => (_p!['pins'] as List).removeAt(i)),
              ),
              onTap: () => _editPin(i),
            ),
          const Divider(height: 24),
          _section('Сигналы', Icons.account_tree, () => _editSignal(null)),
          if (signals.isEmpty)
            Text('Сигналов нет', style: t.textTheme.bodySmall),
          for (var i = 0; i < signals.length; i++)
            ListTile(
              dense: true,
              contentPadding: EdgeInsets.zero,
              leading: Icon(iconFor('${signals[i]['icon'] ?? ''}')),
              title: Text('${signals[i]['name'] ?? signals[i]['id']}'),
              subtitle: Text(_signalSummary(signals[i])),
              trailing: IconButton(
                icon: const Icon(Icons.delete_outline),
                onPressed: () =>
                    _touch(() => (_p!['signals'] as List).removeAt(i)),
              ),
              onTap: () => _editSignal(i),
            ),
          const Divider(height: 24),
          Row(
            children: [
              Icon(Icons.image, size: 18, color: t.colorScheme.primary),
              const SizedBox(width: 6),
              Text(
                'Картинки (${images.length})',
                style: t.textTheme.titleSmall,
              ),
            ],
          ),
          Wrap(
            spacing: 6,
            children: [
              for (final im in images)
                InputChip(
                  label: Text('${im['name']} ${im['w']}×${im['h']}'),
                  onDeleted: () => _touch(
                    () => (_p!['images'] as List).removeWhere(
                      (e) => e is Map && e['name'] == im['name'],
                    ),
                  ),
                ),
            ],
          ),
          if (images.isEmpty)
            Text(
              'Рисуйте в студии ленты и сохраняйте картинки.',
              style: t.textTheme.bodySmall,
            ),
          const SizedBox(height: 14),
          Row(
            children: [
              FilledButton.icon(
                onPressed: _dirty && d.online ? _apply : null,
                icon: const Icon(Icons.upload),
                label: const Text('Применить на плате'),
              ),
              const SizedBox(width: 8),
              if (_dirty)
                TextButton(
                  onPressed: () => setState(_load),
                  child: const Text('Отменить'),
                ),
            ],
          ),
          Text(
            'Плата проверяет всю схему перед применением: занятые пины, возможности пина, лимиты.',
            style: t.textTheme.bodySmall,
          ),
        ],
      ),
    );
  }

  Widget _section(String title, IconData icon, VoidCallback add) {
    final t = Theme.of(context);
    return Row(
      children: [
        Icon(icon, size: 18, color: t.colorScheme.primary),
        const SizedBox(width: 6),
        Expanded(child: Text(title, style: t.textTheme.titleSmall)),
        TextButton.icon(
          onPressed: add,
          icon: const Icon(Icons.add),
          label: const Text('Добавить'),
        ),
      ],
    );
  }

  static IconData _pinIcon(String type) => switch (type) {
    'in' => Icons.input,
    'out' => Icons.output,
    'pwm' => Icons.tune,
    'rgb' => Icons.palette,
    'adc' => Icons.speed,
    'ws2812' => Icons.grid_on,
    'i2c' => Icons.tv,
    'uart' => Icons.cable,
    _ => Icons.memory,
  };

  String _pinSummary(Map<String, dynamic> p) {
    final type = '${p['type']}';
    final parts = pinTypeParts(type);
    final g = gpiosOf(p);
    final gp = [
      for (var k = 0; k < g.length; k++)
        '${parts.length > k && parts[k].isNotEmpty ? '${parts[k]} ' : ''}GPIO${g[k]}',
    ].join(', ');
    final extra = switch (type) {
      'adc' => '×${p['mul'] ?? 1} ${p['unit'] ?? 'В'}',
      'ws2812' =>
        '${p['count'] ?? 1} LED${p['width'] != null && p['width'] != 0 ? ' (${p['width']}×${p['height']})' : ''}',
      'in' => p['active_low'] == true ? 'активен при 0' : 'активен при 1',
      'out' => p['active_low'] == true ? 'включается нулём' : '',
      _ => '',
    };
    return '${pinTypes[type]?.split(' (').first ?? type} · $gp${extra.isEmpty ? '' : ' · $extra'}';
  }

  String _signalSummary(Map<String, dynamic> s) {
    final src = (s['src'] as Map?) ?? const {};
    final st = '${src['type'] ?? 'manual'}';
    final from = switch (st) {
      'pin' => 'вход GPIO${src['pin']}',
      'signal' =>
        '${src['signal']} ${opNames[src['op'] ?? 'same']}${src['value'] != null && (src['op'] == 'gt' || src['op'] == 'lt' || src['op'] == 'scale') ? ' ${src['value']}' : ''}',
      _ => 'вручную',
    };
    final binds = (s['bind'] as List? ?? const []).length;
    return '${s['kind'] == 'value' ? 'число' : 'вкл/выкл'} · $from · выходов: $binds';
  }

  // ---------------------------------------------------------------- pin editor

  Future<void> _editPin(int? index) async {
    final draft = index == null
        ? <String, dynamic>{'type': 'out'}
        : _deep(_pins[index]);
    final others = <int, String>{};
    for (var i = 0; i < _pins.length; i++) {
      if (i == index) continue;
      for (final g in gpiosOf(_pins[i])) {
        others[g] = '${_pins[i]['label'] ?? _pins[i]['type']}';
      }
    }
    final ok = await showDialog<bool>(
      context: context,
      builder: (_) => _PinDialog(draft: draft, hw: d.hw, others: others),
    );
    if (ok != true) return;
    _touch(() {
      final list = (_p!['pins'] as List?) ?? (_p!['pins'] = <dynamic>[]);
      if (index == null) {
        list.add(draft);
      } else {
        list[index] = draft;
      }
    });
  }

  // ---------------------------------------------------------------- signal editor

  Future<void> _editSignal(int? index) async {
    final draft = index == null
        ? <String, dynamic>{
            'id': 's${_signals.length + 1}',
            'name': 'Сигнал ${_signals.length + 1}',
            'kind': 'bool',
            'src': {'type': 'manual'},
            'bind': <dynamic>[],
          }
        : _deep(_signals[index]);
    final ok = await showDialog<bool>(
      context: context,
      builder: (_) => _SignalDialog(
        draft: draft,
        pins: _pins,
        signals: [
          for (var i = 0; i < _signals.length; i++)
            if (i != index)
              (
                id: '${_signals[i]['id']}',
                name: '${_signals[i]['name'] ?? _signals[i]['id']}',
              ),
        ],
        images: [for (final im in _images) '${im['name']}'],
      ),
    );
    if (ok != true) return;
    _touch(() {
      final list = (_p!['signals'] as List?) ?? (_p!['signals'] = <dynamic>[]);
      if (index == null) {
        list.add(draft);
      } else {
        list[index] = draft;
      }
    });
  }
}

// ==================================================================== pin dialog

class _PinDialog extends StatefulWidget {
  const _PinDialog({
    required this.draft,
    required this.hw,
    required this.others,
  });

  final Map<String, dynamic> draft;
  final RaptureHw? hw;
  final Map<int, String> others; // gpio -> who uses it in this preset

  @override
  State<_PinDialog> createState() => _PinDialogState();
}

class _PinDialogState extends State<_PinDialog> {
  Map<String, dynamic> get p => widget.draft;
  String get type => '${p['type']}';

  void _set(String k, Object? v) =>
      setState(() => v == null ? p.remove(k) : p[k] = v);

  Widget _num(
    String k,
    String label,
    num def, {
    String? suffix,
    bool decimal = false,
  }) => TextFormField(
    initialValue: '${p[k] ?? def}',
    keyboardType: TextInputType.numberWithOptions(
      decimal: decimal,
      signed: decimal,
    ),
    decoration: InputDecoration(
      labelText: label,
      suffixText: suffix,
      isDense: true,
    ),
    onChanged: (v) => _set(
      k,
      decimal ? num.tryParse(v.replaceAll(',', '.')) : int.tryParse(v),
    ),
  );

  Widget _switch(
    String k,
    String title, {
    String? subtitle,
    bool def = false,
  }) => SwitchListTile(
    contentPadding: EdgeInsets.zero,
    dense: true,
    title: Text(title),
    subtitle: subtitle == null ? null : Text(subtitle),
    value: p[k] == true || (p[k] == null && def),
    onChanged: (v) => _set(k, v),
  );

  @override
  Widget build(BuildContext context) {
    final n = pinTypeGpios(type);
    final parts = pinTypeParts(type);
    var g = gpiosOf(p);
    if (g.length != n) {
      g = [...g.take(n), for (var i = g.length; i < n; i++) -1];
    }
    final role = widget.hw?.role(type) ?? [for (var i = 1; i <= 21; i++) i];
    return AlertDialog(
      title: const Text('Пин'),
      content: SizedBox(
        width: 460,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              DropdownButtonFormField<String>(
                initialValue: pinTypes.containsKey(type) ? type : 'out',
                isExpanded: true,
                decoration: const InputDecoration(labelText: 'Что подключено'),
                items: [
                  for (final e in pinTypes.entries)
                    DropdownMenuItem(value: e.key, child: Text(e.value)),
                ],
                onChanged: (v) => setState(() {
                  p['type'] = v;
                  p.remove('gpio');
                }),
              ),
              TextFormField(
                initialValue: '${p['label'] ?? ''}',
                maxLength: 31,
                decoration: const InputDecoration(
                  labelText: 'Подпись (видна в карте пинов)',
                  isDense: true,
                ),
                onChanged: (v) => _set('label', v.isEmpty ? null : v),
              ),
              Wrap(
                spacing: 12,
                children: [
                  for (var k = 0; k < n; k++)
                    SizedBox(
                      width: n == 1 ? 420 : 136,
                      child: DropdownButtonFormField<int>(
                        key: ValueKey('g$type$k${g[k]}'),
                        initialValue: role.contains(g[k]) ? g[k] : null,
                        isExpanded: true,
                        decoration: InputDecoration(
                          labelText: parts[k].isEmpty
                              ? 'GPIO'
                              : '${parts[k]} GPIO',
                          isDense: true,
                        ),
                        items: [
                          for (final x in role)
                            DropdownMenuItem(
                              value: x,
                              enabled: !widget.others.containsKey(x),
                              child: Text(
                                'GPIO$x${widget.hw?.map.pin(x)?.adc == 1
                                    ? ' · ADC1'
                                    : widget.hw?.map.pin(x)?.adc == 2
                                    ? ' · ADC2'
                                    : ''}'
                                '${widget.others.containsKey(x) ? ' — ${widget.others[x]}' : ''}',
                                overflow: TextOverflow.ellipsis,
                                style: widget.others.containsKey(x)
                                    ? const TextStyle(color: Colors.grey)
                                    : null,
                              ),
                            ),
                        ],
                        onChanged: (v) => setState(() {
                          g[k] = v ?? -1;
                          p['gpio'] = n == 1 ? g[0] : [...g];
                        }),
                      ),
                    ),
                ],
              ),
              const SizedBox(height: 8),
              ...switch (type) {
                'in' => [
                  DropdownButtonFormField<String>(
                    initialValue: '${p['pull'] ?? 'up'}',
                    decoration: const InputDecoration(
                      labelText: 'Подтяжка',
                      isDense: true,
                    ),
                    items: const [
                      DropdownMenuItem(
                        value: 'up',
                        child: Text('к +3,3 В (кнопка на GND)'),
                      ),
                      DropdownMenuItem(
                        value: 'down',
                        child: Text('к GND (кнопка на +3,3 В)'),
                      ),
                      DropdownMenuItem(
                        value: 'none',
                        child: Text('без подтяжки'),
                      ),
                    ],
                    onChanged: (v) => _set('pull', v),
                  ),
                  _switch(
                    'active_low',
                    'Активен при 0',
                    subtitle: 'кнопка на GND / датчик замыкает на землю',
                    def: false,
                  ),
                  _num('debounce_ms', 'Антидребезг', 30, suffix: 'мс'),
                ],
                'out' => [
                  _switch(
                    'active_low',
                    'Включается нулём',
                    subtitle: 'для модулей реле с инверсным входом',
                  ),
                  _switch('init', 'Включён, пока им не управляет сигнал'),
                ],
                'pwm' => [
                  _num('freq', 'Частота', 5000, suffix: 'Гц'),
                  _switch('active_low', 'Инверсия'),
                ],
                'rgb' => [
                  _switch(
                    'common_anode',
                    'Общий анод (+)',
                    subtitle: 'цвета включаются нулём',
                  ),
                ],
                'adc' => [
                  Text(
                    'Значение = напряжение на пине × множитель + сдвиг. Делитель 1:1 (две равные '
                    'резисторы) → множитель 2. На пин не больше ~2,5 В.',
                    style: Theme.of(context).textTheme.bodySmall,
                  ),
                  Row(
                    children: [
                      Expanded(
                        child: _num('mul', 'Множитель', 1, decimal: true),
                      ),
                      const SizedBox(width: 12),
                      Expanded(
                        child: _num('offset', 'Сдвиг', 0, decimal: true),
                      ),
                    ],
                  ),
                  Wrap(
                    spacing: 6,
                    children: [
                      for (final m in const [1, 2, 3, 5.7, 11])
                        ActionChip(
                          label: Text('×$m'),
                          onPressed: () => _set('mul', m),
                        ),
                    ],
                  ),
                  Row(
                    children: [
                      Expanded(
                        child: TextFormField(
                          initialValue: '${p['unit'] ?? 'В'}',
                          decoration: const InputDecoration(
                            labelText: 'Единица',
                            isDense: true,
                          ),
                          onChanged: (v) => _set('unit', v),
                        ),
                      ),
                      const SizedBox(width: 12),
                      Expanded(
                        child: _num('decimals', 'Знаков после запятой', 2),
                      ),
                    ],
                  ),
                ],
                'ws2812' => [
                  _num('count', 'Светодиодов', 1),
                  Wrap(
                    spacing: 6,
                    children: [
                      ActionChip(
                        label: const Text('Матрица 8×8 (64)'),
                        onPressed: () => setState(() {
                          p['count'] = 64;
                          p['width'] = 8;
                          p['height'] = 8;
                          p['serpentine'] = true;
                        }),
                      ),
                      ActionChip(
                        label: const Text('Лента 30'),
                        onPressed: () => setState(() {
                          p['count'] = 30;
                          p.remove('width');
                          p.remove('height');
                        }),
                      ),
                      ActionChip(
                        label: const Text('Один RGB'),
                        onPressed: () => setState(() {
                          p['count'] = 1;
                          p.remove('width');
                          p.remove('height');
                        }),
                      ),
                    ],
                  ),
                  Row(
                    children: [
                      Expanded(child: _num('width', 'Ширина (матрица)', 0)),
                      const SizedBox(width: 12),
                      Expanded(child: _num('height', 'Высота', 0)),
                    ],
                  ),
                  _switch(
                    'serpentine',
                    'Змейкой',
                    subtitle: 'чётные строки идут обратно (так паяны почти все матрицы)',
                  ),
                  DropdownButtonFormField<String>(
                    initialValue: '${p['order'] ?? 'GRB'}',
                    decoration: const InputDecoration(
                      labelText: 'Порядок цветов',
                      isDense: true,
                    ),
                    items: [
                      for (final o in const [
                        'GRB',
                        'RGB',
                        'BRG',
                        'RBG',
                        'GBR',
                        'BGR',
                      ])
                        DropdownMenuItem(
                          value: o,
                          child: Text(o == 'GRB' ? 'GRB (WS2812B)' : o),
                        ),
                    ],
                    onChanged: (v) => _set('order', v),
                  ),
                  _num('brightness', 'Яркость 1–255 (ток!)', 40),
                ],
                'i2c' => [
                  DropdownButtonFormField<int>(
                    initialValue: (p['addr'] as num?)?.toInt() == 61 ? 61 : 60,
                    decoration: const InputDecoration(
                      labelText: 'Адрес экрана',
                      isDense: true,
                    ),
                    items: const [
                      DropdownMenuItem(value: 60, child: Text('0x3C')),
                      DropdownMenuItem(value: 61, child: Text('0x3D')),
                    ],
                    onChanged: (v) {
                      _set('addr', v);
                      _set('device', 'ssd1306');
                    },
                  ),
                ],
                'uart' => [_num('baud', 'Скорость', 2400, suffix: 'бод')],
                _ => const <Widget>[],
              },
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
          onPressed: g.every((x) => x >= 0)
              ? () => Navigator.pop(context, true)
              : null,
          child: const Text('Готово'),
        ),
      ],
    );
  }
}

// ==================================================================== signal dialog

class _SignalDialog extends StatefulWidget {
  const _SignalDialog({
    required this.draft,
    required this.pins,
    required this.signals,
    required this.images,
  });

  final Map<String, dynamic> draft;
  final List<Map<String, dynamic>> pins;
  final List<({String id, String name})> signals;
  final List<String> images;

  @override
  State<_SignalDialog> createState() => _SignalDialogState();
}

class _SignalDialogState extends State<_SignalDialog> {
  Map<String, dynamic> get s => widget.draft;
  Map<String, dynamic> get src =>
      (s['src'] as Map?)?.cast<String, dynamic>() ??
      (s['src'] = <String, dynamic>{'type': 'manual'});
  List get binds => (s['bind'] as List?) ?? (s['bind'] = <dynamic>[]);

  void _set(Map m, String k, Object? v) =>
      setState(() => v == null ? m.remove(k) : m[k] = v);

  Map<String, dynamic>? _pin(int gpio) {
    for (final p in widget.pins) {
      if (gpiosOf(p).isNotEmpty && gpiosOf(p).first == gpio) return p;
    }
    return null;
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final inputs = [
      for (final p in widget.pins)
        if (p['type'] == 'in' || p['type'] == 'adc') p,
    ];
    final outputs = [
      for (final p in widget.pins)
        if (pinTypeIsOutput('${p['type']}')) p,
    ];
    final st = '${src['type'] ?? 'manual'}';
    return AlertDialog(
      title: const Text('Сигнал'),
      content: SizedBox(
        width: 520,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  IconButton.filledTonal(
                    tooltip: 'Иконка',
                    icon: Icon(iconFor('${s['icon'] ?? ''}')),
                    onPressed: () async {
                      final i = await pickIcon(context, '${s['icon'] ?? ''}');
                      if (i != null) _set(s, 'icon', i.isEmpty ? null : i);
                    },
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: TextFormField(
                      initialValue: '${s['name'] ?? ''}',
                      maxLength: 31,
                      decoration: const InputDecoration(labelText: 'Название'),
                      onChanged: (v) => _set(s, 'name', v),
                    ),
                  ),
                ],
              ),
              Wrap(
                spacing: 12,
                crossAxisAlignment: WrapCrossAlignment.center,
                children: [
                  SizedBox(
                    width: 200,
                    child: TextFormField(
                      initialValue: '${s['id'] ?? ''}',
                      maxLength: 15,
                      decoration: const InputDecoration(
                        labelText: 'ID (латиницей, для связей)',
                        isDense: true,
                      ),
                      onChanged: (v) => _set(s, 'id', v.trim()),
                    ),
                  ),
                  SegmentedButton<String>(
                    segments: const [
                      ButtonSegment(value: 'bool', label: Text('вкл/выкл')),
                      ButtonSegment(value: 'value', label: Text('число')),
                    ],
                    selected: {s['kind'] == 'value' ? 'value' : 'bool'},
                    onSelectionChanged: (v) => _set(s, 'kind', v.first),
                  ),
                ],
              ),
              if (s['kind'] == 'value')
                Row(
                  children: [
                    Expanded(
                      child: TextFormField(
                        initialValue: '${s['unit'] ?? ''}',
                        decoration: const InputDecoration(
                          labelText: 'Единица',
                          isDense: true,
                        ),
                        onChanged: (v) => _set(s, 'unit', v),
                      ),
                    ),
                    const SizedBox(width: 12),
                    Expanded(
                      child: TextFormField(
                        initialValue: '${s['decimals'] ?? 2}',
                        keyboardType: TextInputType.number,
                        decoration: const InputDecoration(
                          labelText: 'Знаков после запятой',
                          isDense: true,
                        ),
                        onChanged: (v) => _set(s, 'decimals', int.tryParse(v)),
                      ),
                    ),
                  ],
                ),
              SwitchListTile(
                contentPadding: EdgeInsets.zero,
                dense: true,
                title: const Text('Показывать на экране и в панели'),
                value: s['show'] != false,
                onChanged: (v) => _set(s, 'show', v),
              ),
              const Divider(),
              Text('Откуда берётся', style: t.textTheme.titleSmall),
              DropdownButtonFormField<String>(
                initialValue: srcNames.containsKey(st) && st != 'module'
                    ? st
                    : 'manual',
                isExpanded: true,
                decoration: const InputDecoration(isDense: true),
                items: [
                  for (final e in srcNames.entries)
                    if (e.key != 'module')
                      DropdownMenuItem(value: e.key, child: Text(e.value)),
                ],
                onChanged: (v) =>
                    setState(() => s['src'] = <String, dynamic>{'type': v}),
              ),
              if (st == 'pin')
                DropdownButtonFormField<int>(
                  initialValue:
                      inputs.any((p) => gpiosOf(p).first == src['pin'])
                      ? src['pin'] as int
                      : null,
                  isExpanded: true,
                  decoration: const InputDecoration(
                    labelText: 'Вход',
                    isDense: true,
                  ),
                  items: [
                    for (final p in inputs)
                      DropdownMenuItem(
                        value: gpiosOf(p).first,
                        child: Text(
                          '${p['label'] ?? p['type']} · GPIO${gpiosOf(p).first}',
                        ),
                      ),
                  ],
                  onChanged: (v) => _set(src, 'pin', v),
                ),
              if (st == 'signal') ...[
                DropdownButtonFormField<String>(
                  initialValue: widget.signals.any((x) => x.id == src['signal'])
                      ? src['signal'] as String
                      : null,
                  isExpanded: true,
                  decoration: const InputDecoration(
                    labelText: 'Сигнал',
                    isDense: true,
                  ),
                  items: [
                    for (final x in widget.signals)
                      DropdownMenuItem(value: x.id, child: Text(x.name)),
                  ],
                  onChanged: (v) => _set(src, 'signal', v),
                ),
                DropdownButtonFormField<String>(
                  initialValue: opNames.containsKey(src['op'])
                      ? src['op'] as String
                      : 'same',
                  decoration: const InputDecoration(
                    labelText: 'Как',
                    isDense: true,
                  ),
                  items: [
                    for (final e in opNames.entries)
                      DropdownMenuItem(value: e.key, child: Text(e.value)),
                  ],
                  onChanged: (v) => _set(src, 'op', v),
                ),
                if (src['op'] == 'gt' ||
                    src['op'] == 'lt' ||
                    src['op'] == 'scale')
                  Row(
                    children: [
                      Expanded(
                        child: TextFormField(
                          initialValue: '${src['value'] ?? 0}',
                          keyboardType: const TextInputType.numberWithOptions(
                            decimal: true,
                            signed: true,
                          ),
                          decoration: InputDecoration(
                            labelText: src['op'] == 'scale'
                                ? 'Множитель'
                                : 'Порог',
                            isDense: true,
                          ),
                          onChanged: (v) => _set(
                            src,
                            'value',
                            num.tryParse(v.replaceAll(',', '.')),
                          ),
                        ),
                      ),
                      if (src['op'] != 'scale') ...[
                        const SizedBox(width: 12),
                        Expanded(
                          child: TextFormField(
                            initialValue: '${src['hyst'] ?? 0}',
                            keyboardType: const TextInputType.numberWithOptions(
                              decimal: true,
                            ),
                            decoration: const InputDecoration(
                              labelText: 'Гистерезис',
                              isDense: true,
                            ),
                            onChanged: (v) => _set(
                              src,
                              'hyst',
                              num.tryParse(v.replaceAll(',', '.')),
                            ),
                          ),
                        ),
                      ],
                    ],
                  ),
              ],
              const Divider(),
              Row(
                children: [
                  Expanded(
                    child: Text(
                      'Выходы (все работают вместе)',
                      style: t.textTheme.titleSmall,
                    ),
                  ),
                  TextButton.icon(
                    onPressed: outputs.isEmpty
                        ? null
                        : () => setState(
                            () => binds.add(<String, dynamic>{
                              'pin': gpiosOf(outputs.first).first,
                            }),
                          ),
                    icon: const Icon(Icons.add),
                    label: const Text('Выход'),
                  ),
                ],
              ),
              if (outputs.isEmpty)
                Text(
                  'Сначала добавьте пины-выходы (выход, ШИМ, RGB, лента).',
                  style: t.textTheme.bodySmall,
                ),
              for (var i = 0; i < binds.length; i++) _bind(context, i, outputs),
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
          onPressed: '${s['id'] ?? ''}'.isEmpty
              ? null
              : () => Navigator.pop(context, true),
          child: const Text('Готово'),
        ),
      ],
    );
  }

  Widget _bind(
    BuildContext context,
    int i,
    List<Map<String, dynamic>> outputs,
  ) {
    final t = Theme.of(context);
    final b = (binds[i] as Map).cast<String, dynamic>();
    binds[i] = b;
    final pin = _pin((b['pin'] as num?)?.toInt() ?? -1);
    final type = '${pin?['type'] ?? ''}';
    final hasFx = b['fx'] is Map;
    final hasFxOff = b['fx_off'] is Map;
    final isValue = s['kind'] == 'value';
    final strip = type == 'ws2812';
    final matrix = strip && (pin?['width'] ?? 0) != 0;
    return Card(
      margin: const EdgeInsets.symmetric(vertical: 6),
      color: t.colorScheme.surfaceContainerHighest.withValues(alpha: 0.4),
      child: Padding(
        padding: const EdgeInsets.all(8),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                Expanded(
                  child: DropdownButtonFormField<int>(
                    initialValue: pin == null ? null : gpiosOf(pin).first,
                    isExpanded: true,
                    decoration: const InputDecoration(
                      labelText: 'Пин',
                      isDense: true,
                    ),
                    items: [
                      for (final p in outputs)
                        DropdownMenuItem(
                          value: gpiosOf(p).first,
                          child: Text(
                            '${p['label'] ?? p['type']} · GPIO${gpiosOf(p).first}',
                            overflow: TextOverflow.ellipsis,
                          ),
                        ),
                    ],
                    onChanged: (v) => _set(b, 'pin', v),
                  ),
                ),
                IconButton(
                  icon: const Icon(Icons.delete_outline),
                  onPressed: () => setState(() => binds.removeAt(i)),
                ),
              ],
            ),
            CheckboxListTile(
              contentPadding: EdgeInsets.zero,
              dense: true,
              title: const Text('Наоборот (вкл, когда сигнал выкл)'),
              value: b['inv'] == true,
              onChanged: (v) => _set(b, 'inv', v == true ? true : null),
            ),
            if (type == 'rgb' || strip)
              Wrap(
                spacing: 8,
                children: [
                  ColorField(
                    label: 'Цвет вкл',
                    value: '${b['color'] ?? '#ffffff'}',
                    onChanged: (v) => _set(b, 'color', v),
                  ),
                  ColorField(
                    label: 'Цвет выкл',
                    value: '${b['color_off'] ?? '#000000'}',
                    onChanged: (v) => _set(b, 'color_off', v),
                  ),
                ],
              ),
            if (strip)
              Row(
                children: [
                  Expanded(
                    child: TextFormField(
                      initialValue: b['seg'] is List
                          ? '${(b['seg'] as List)[0]}'
                          : '',
                      keyboardType: TextInputType.number,
                      decoration: const InputDecoration(
                        labelText: 'Участок: с LED',
                        isDense: true,
                      ),
                      onChanged: (v) => setState(() {
                        final len = b['seg'] is List
                            ? (b['seg'] as List)[1]
                            : (pin?['count'] ?? 1);
                        final from = int.tryParse(v);
                        if (from == null) {
                          b.remove('seg');
                        } else {
                          b['seg'] = [from, len];
                        }
                      }),
                    ),
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: TextFormField(
                      initialValue: b['seg'] is List
                          ? '${(b['seg'] as List)[1]}'
                          : '',
                      keyboardType: TextInputType.number,
                      decoration: const InputDecoration(
                        labelText: 'сколько (пусто = все)',
                        isDense: true,
                      ),
                      onChanged: (v) => setState(() {
                        final len = int.tryParse(v);
                        final from = b['seg'] is List
                            ? (b['seg'] as List)[0]
                            : 0;
                        if (len == null) {
                          b.remove('seg');
                        } else {
                          b['seg'] = [from, len];
                        }
                      }),
                    ),
                  ),
                ],
              ),
            if (type == 'pwm' && !isValue)
              TextFormField(
                initialValue: '${b['level'] ?? 100}',
                keyboardType: TextInputType.number,
                decoration: const InputDecoration(
                  labelText: 'Уровень при вкл, %',
                  isDense: true,
                ),
                onChanged: (v) => _set(b, 'level', int.tryParse(v)),
              ),
            if (isValue && (type == 'pwm' || strip))
              Row(
                children: [
                  Expanded(
                    child: TextFormField(
                      initialValue: '${b['min'] ?? 0}',
                      keyboardType: const TextInputType.numberWithOptions(
                        decimal: true,
                        signed: true,
                      ),
                      decoration: const InputDecoration(
                        labelText: 'Значение = 0 %',
                        isDense: true,
                      ),
                      onChanged: (v) =>
                          _set(b, 'min', num.tryParse(v.replaceAll(',', '.'))),
                    ),
                  ),
                  const SizedBox(width: 12),
                  Expanded(
                    child: TextFormField(
                      initialValue: '${b['max'] ?? 100}',
                      keyboardType: const TextInputType.numberWithOptions(
                        decimal: true,
                        signed: true,
                      ),
                      decoration: const InputDecoration(
                        labelText: 'Значение = 100 %',
                        isDense: true,
                      ),
                      onChanged: (v) =>
                          _set(b, 'max', num.tryParse(v.replaceAll(',', '.'))),
                    ),
                  ),
                ],
              ),
            SwitchListTile(
              contentPadding: EdgeInsets.zero,
              dense: true,
              title: const Text('Эффект, когда включено'),
              subtitle: Text(
                strip ? 'шкала, мигание, радуга, текст…' : 'мигание, дыхание…',
              ),
              value: hasFx,
              onChanged: (v) => _set(
                b,
                'fx',
                v
                    ? <String, dynamic>{
                        'fx': isValue && strip ? 'bar' : 'blink',
                      }
                    : null,
              ),
            ),
            if (hasFx)
              FxEditor(
                fx: (b['fx'] as Map).cast<String, dynamic>(),
                onChanged: () => setState(() {}),
                signals: widget.signals,
                images: widget.images,
                matrix: matrix,
                showSignal: false,
              ),
            if (strip || type == 'rgb')
              SwitchListTile(
                contentPadding: EdgeInsets.zero,
                dense: true,
                title: const Text('Эффект, когда выключено'),
                value: hasFxOff,
                onChanged: (v) => _set(
                  b,
                  'fx_off',
                  v
                      ? <String, dynamic>{'fx': 'breathe', 'color': '#202020'}
                      : null,
                ),
              ),
            if (hasFxOff)
              FxEditor(
                fx: (b['fx_off'] as Map).cast<String, dynamic>(),
                onChanged: () => setState(() {}),
                signals: widget.signals,
                images: widget.images,
                matrix: matrix,
                showSignal: false,
              ),
          ],
        ),
      ),
    );
  }
}
