import 'package:flutter/material.dart';

/// "#rrggbb" <-> Color
Color hexColor(String? s, [Color fallback = Colors.black]) {
  if (s == null) return fallback;
  var h = s.startsWith('#') ? s.substring(1) : s;
  if (h.length != 6) return fallback;
  final v = int.tryParse(h, radix: 16);
  return v == null ? fallback : Color(0xFF000000 | v);
}

String colorHex(Color c) =>
    '#${(c.toARGB32() & 0xFFFFFF).toRadixString(16).padLeft(6, '0')}';

const _palette = [
  0xFFFFFF,
  0xFF0000,
  0xFF4000,
  0xFF8000,
  0xFFC000,
  0xFFFF00,
  0x80FF00,
  0x00FF00,
  0x00FF80,
  0x00FFFF,
  0x0080FF,
  0x0000FF,
  0x8000FF,
  0xFF00FF,
  0xFF0080,
  0x000000,
  0xFFB070,
  0xFFE0C0,
  0x804000,
  0x404040,
  0x00A0FF,
  0x20C080,
  0xC00000,
  0x606000,
];

/// Swatch button: tap to choose a color.
class ColorField extends StatelessWidget {
  const ColorField({
    super.key,
    required this.label,
    required this.value,
    required this.onChanged,
  });

  final String label;
  final String value; // "#rrggbb"
  final ValueChanged<String> onChanged;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final c = hexColor(value);
    return InkWell(
      borderRadius: BorderRadius.circular(8),
      onTap: () async {
        final v = await pickColor(context, value, title: label);
        if (v != null) onChanged(v);
      },
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 6),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Container(
              width: 28,
              height: 28,
              decoration: BoxDecoration(
                color: c,
                borderRadius: BorderRadius.circular(6),
                border: Border.all(color: t.colorScheme.outline),
              ),
            ),
            const SizedBox(width: 6),
            Flexible(
              child: Text(
                label,
                style: t.textTheme.bodySmall,
                overflow: TextOverflow.ellipsis,
              ),
            ),
          ],
        ),
      ),
    );
  }
}

Future<String?> pickColor(
  BuildContext context,
  String current, {
  String title = 'Цвет',
}) => showDialog<String>(
  context: context,
  builder: (_) =>
      _ColorDialog(initial: hexColor(current, Colors.white), title: title),
);

class _ColorDialog extends StatefulWidget {
  const _ColorDialog({required this.initial, required this.title});

  final Color initial;
  final String title;

  @override
  State<_ColorDialog> createState() => _ColorDialogState();
}

class _ColorDialogState extends State<_ColorDialog> {
  late HSVColor _hsv = HSVColor.fromColor(widget.initial);
  late final _hex = TextEditingController(text: colorHex(widget.initial));

  void _set(HSVColor h) => setState(() {
    _hsv = h;
    _hex.text = colorHex(h.toColor());
  });

  @override
  Widget build(BuildContext context) {
    final c = _hsv.toColor();
    return AlertDialog(
      title: Text(widget.title),
      content: SizedBox(
        width: 340,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Wrap(
              spacing: 6,
              runSpacing: 6,
              children: [
                for (final p in _palette)
                  InkWell(
                    onTap: () =>
                        _set(HSVColor.fromColor(Color(0xFF000000 | p))),
                    child: Container(
                      width: 32,
                      height: 32,
                      decoration: BoxDecoration(
                        color: Color(0xFF000000 | p),
                        borderRadius: BorderRadius.circular(6),
                        border: Border.all(color: Colors.grey),
                      ),
                    ),
                  ),
              ],
            ),
            const SizedBox(height: 12),
            Row(
              children: [
                const SizedBox(width: 70, child: Text('Оттенок')),
                Expanded(
                  child: Slider(
                    value: _hsv.hue,
                    max: 360,
                    activeColor: HSVColor.fromAHSV(1, _hsv.hue, 1, 1).toColor(),
                    onChanged: (v) => _set(_hsv.withHue(v)),
                  ),
                ),
              ],
            ),
            Row(
              children: [
                const SizedBox(width: 70, child: Text('Насыщ.')),
                Expanded(
                  child: Slider(
                    value: _hsv.saturation,
                    onChanged: (v) => _set(_hsv.withSaturation(v)),
                  ),
                ),
              ],
            ),
            Row(
              children: [
                const SizedBox(width: 70, child: Text('Яркость')),
                Expanded(
                  child: Slider(
                    value: _hsv.value,
                    onChanged: (v) => _set(_hsv.withValue(v)),
                  ),
                ),
              ],
            ),
            Row(
              children: [
                Container(
                  width: 48,
                  height: 36,
                  decoration: BoxDecoration(
                    color: c,
                    borderRadius: BorderRadius.circular(6),
                    border: Border.all(color: Colors.grey),
                  ),
                ),
                const SizedBox(width: 12),
                Expanded(
                  child: TextField(
                    controller: _hex,
                    decoration: const InputDecoration(
                      labelText: 'HEX',
                      isDense: true,
                    ),
                    onSubmitted: (v) {
                      final col = hexColor(v, c);
                      _set(HSVColor.fromColor(col));
                    },
                  ),
                ),
              ],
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
          onPressed: () =>
              Navigator.pop(context, colorHex(hexColor(_hex.text, c))),
          child: const Text('Выбрать'),
        ),
      ],
    );
  }
}
