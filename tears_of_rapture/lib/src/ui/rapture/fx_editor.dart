import 'package:flutter/material.dart';

import '../../rapture_models.dart';
import 'color_picker.dart';

const _usesColor = {
  'solid',
  'blink',
  'breathe',
  'chase',
  'comet',
  'scanner',
  'sparkle',
  'twinkle',
  'gradient',
  'wipe',
  'rain',
  'bar',
  'level_color',
  'text',
};
const _usesColor2 = {'gradient', 'bar', 'level_color', 'twinkle', 'rain'};
const _usesBg = {
  'blink',
  'breathe',
  'chase',
  'comet',
  'scanner',
  'sparkle',
  'twinkle',
  'wipe',
  'rain',
  'bar',
  'text',
};
const _static = {'none', 'solid', 'level_color', 'image', 'bar'};
const _usesIntensity = {'comet', 'scanner', 'sparkle', 'fire', 'rain'};
const _usesValue = {'bar', 'level_color', 'text'};

/// Edits an effect object {"fx": "...", "color": "#..", ...} in place.
class FxEditor extends StatelessWidget {
  const FxEditor({
    super.key,
    required this.fx,
    required this.onChanged,
    this.signals = const [],
    this.images = const [],
    this.matrix = false,
    this.showSignal = true,
  });

  final Map<String, dynamic> fx;
  final VoidCallback onChanged;
  final List<({String id, String name})> signals;
  final List<String> images;
  final bool matrix; // the target is a matrix: text and 2D effects make sense
  final bool showSignal; // a binding gets its value from its own signal

  void _set(String k, Object? v) {
    if (v == null) {
      fx.remove(k);
    } else {
      fx[k] = v;
    }
    onChanged();
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final type = (fx['fx'] as String?) ?? 'solid';
    Widget slider(
      String k,
      String label,
      int def, {
      int min = 1,
      int max = 255,
    }) {
      final v = ((fx[k] as num?)?.toInt() ?? def).clamp(min, max);
      return Row(
        children: [
          SizedBox(
            width: 110,
            child: Text(label, style: t.textTheme.bodySmall),
          ),
          Expanded(
            child: Slider(
              value: v.toDouble(),
              min: min.toDouble(),
              max: max.toDouble(),
              onChanged: (x) => _set(k, x.round()),
            ),
          ),
          SizedBox(width: 36, child: Text('$v', style: t.textTheme.bodySmall)),
        ],
      );
    }

    final frames = [
      for (final f in (fx['frames'] as List? ?? const []))
        if (f is String) f,
      if (fx['image'] is String) fx['image'] as String,
    ];

    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        DropdownButtonFormField<String>(
          key: ValueKey('fx-$type'),
          initialValue: fxNames.containsKey(type) ? type : 'solid',
          isExpanded: true,
          decoration: const InputDecoration(labelText: 'Эффект', isDense: true),
          items: [
            for (final e in fxNames.entries)
              DropdownMenuItem(
                value: e.key,
                child: Text(
                  e.value +
                      (e.key == 'text' && !matrix ? '  (только матрица)' : ''),
                ),
              ),
          ],
          onChanged: (v) => _set('fx', v),
        ),
        const SizedBox(height: 6),
        Wrap(
          spacing: 8,
          children: [
            if (_usesColor.contains(type))
              ColorField(
                label: type == 'bar' || type == 'level_color' ? 'Мин.' : 'Цвет',
                value: fx['color'] as String? ?? '#ffffff',
                onChanged: (v) => _set('color', v),
              ),
            if (_usesColor2.contains(type))
              ColorField(
                label: type == 'bar' || type == 'level_color'
                    ? 'Макс.'
                    : type == 'rain'
                    ? 'Капля'
                    : 'Цвет 2',
                value: fx['color2'] as String? ?? '#0000ff',
                onChanged: (v) => _set('color2', v),
              ),
            if (_usesBg.contains(type))
              ColorField(
                label: 'Фон (чёрный = прозрачный)',
                value: fx['color3'] as String? ?? '#000000',
                onChanged: (v) => _set('color3', v),
              ),
          ],
        ),
        if (!_static.contains(type)) slider('speed', 'Скорость', 128),
        if (_usesIntensity.contains(type))
          slider(
            'intensity',
            type == 'sparkle'
                ? 'Плотность'
                : type == 'fire'
                ? 'Сила'
                : 'Хвост',
            128,
          ),
        slider('brightness', 'Яркость слоя', 255),
        if (type == 'text')
          TextFormField(
            initialValue: fx['text'] as String? ?? '',
            decoration: const InputDecoration(
              labelText: 'Текст (пусто = значение сигнала цифрами)',
              isDense: true,
            ),
            onChanged: (v) => _set('text', v.isEmpty ? null : v),
          ),
        if (_usesValue.contains(type) && showSignal) ...[
          DropdownButtonFormField<String>(
            initialValue: signals.any((s) => s.id == fx['signal'])
                ? fx['signal'] as String
                : '',
            isExpanded: true,
            decoration: const InputDecoration(
              labelText: 'Показывать сигнал',
              isDense: true,
            ),
            items: [
              const DropdownMenuItem(value: '', child: Text('—')),
              for (final s in signals)
                DropdownMenuItem(value: s.id, child: Text(s.name)),
            ],
            onChanged: (v) => _set('signal', v == null || v.isEmpty ? null : v),
          ),
        ],
        if (type == 'bar' || type == 'level_color')
          Row(
            children: [
              Expanded(
                child: TextFormField(
                  initialValue: '${fx['min'] ?? 0}',
                  keyboardType: const TextInputType.numberWithOptions(
                    decimal: true,
                    signed: true,
                  ),
                  decoration: const InputDecoration(
                    labelText: 'Значение мин.',
                    isDense: true,
                  ),
                  onChanged: (v) =>
                      _set('min', num.tryParse(v.replaceAll(',', '.'))),
                ),
              ),
              const SizedBox(width: 12),
              Expanded(
                child: TextFormField(
                  initialValue: '${fx['max'] ?? 100}',
                  keyboardType: const TextInputType.numberWithOptions(
                    decimal: true,
                    signed: true,
                  ),
                  decoration: const InputDecoration(
                    labelText: 'Значение макс.',
                    isDense: true,
                  ),
                  onChanged: (v) =>
                      _set('max', num.tryParse(v.replaceAll(',', '.'))),
                ),
              ),
            ],
          ),
        if (type == 'image') ...[
          const SizedBox(height: 6),
          Text(
            images.isEmpty
                ? 'В пресете нет картинок: нарисуйте и сохраните в студии.'
                : 'Кадры по порядку (одна картинка или анимация):',
            style: t.textTheme.bodySmall,
          ),
          Wrap(
            spacing: 6,
            children: [
              for (final name in images)
                FilterChip(
                  label: Text(
                    frames.contains(name)
                        ? '${frames.indexOf(name) + 1}. $name'
                        : name,
                  ),
                  selected: frames.contains(name),
                  onSelected: (on) {
                    final next = [...frames]..remove(name);
                    if (on) next.add(name);
                    fx.remove('image');
                    _set('frames', next);
                  },
                ),
            ],
          ),
          if (frames.length > 1)
            slider('frame_ms', 'Кадр, мс', 300, min: 20, max: 3000),
        ],
      ],
    );
  }
}
