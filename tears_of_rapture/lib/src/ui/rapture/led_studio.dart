import 'dart:async';

import 'package:flutter/material.dart';

import '../../device.dart';
import '../../rapture_models.dart';
import '../widgets.dart';
import '../zap_view.dart' show RunJob;
import 'color_picker.dart';
import 'fx_editor.dart';

/// Studio for one WS2812 strip / matrix: live view, effects, drawing, images.
class LedStudioCard extends StatefulWidget {
  const LedStudioCard({
    super.key,
    required this.device,
    required this.gpio,
    required this.run,
  });

  final PumpDevice device;
  final int gpio;
  final RunJob run;

  @override
  State<LedStudioCard> createState() => _LedStudioCardState();
}

class _LedStudioCardState extends State<LedStudioCard> {
  PumpDevice get d => widget.device;
  Timer? _poll;
  LedFrame? _frame;
  bool _busy = false;
  int _tab = 0; // 0 effect, 1 draw

  Map<String, dynamic> _fx = {'fx': 'rainbow_cycle', 'speed': 128};
  final _segFrom = TextEditingController(text: '0');
  final _segLen = TextEditingController(text: '');

  // drawing
  List<Color>? _canvas;
  String _brush = '#ff0000';
  bool _liveDraw = true;
  Timer? _sendTimer;

  @override
  void initState() {
    super.initState();
    _poll = Timer.periodic(
      const Duration(milliseconds: 250),
      (_) => _refresh(),
    );
    final base = _pinEntry()?['fx'];
    if (base is Map) {
      _fx = base.cast<String, dynamic>().map((k, v) => MapEntry(k, v));
    }
  }

  @override
  void dispose() {
    _poll?.cancel();
    _sendTimer?.cancel();
    super.dispose();
  }

  Map<String, dynamic>? _pinEntry() {
    for (final p in (d.preset?['pins'] as List? ?? const [])) {
      if (p is! Map) continue;
      final g = p['gpio'];
      if (g == widget.gpio ||
          (g is List && g.isNotEmpty && g.first == widget.gpio)) {
        return p.cast<String, dynamic>();
      }
    }
    return null;
  }

  Future<void> _refresh() async {
    if (_busy || !mounted || !d.online) return;
    _busy = true;
    try {
      final f = await d.ledFrame(widget.gpio);
      if (mounted && f != null) {
        setState(() {
          _frame = f;
          if (_canvas == null || _canvas!.length != f.count) {
            _canvas = List.filled(f.count, Colors.black);
          }
        });
      }
    } catch (_) {
      // board busy / link lost: the next tick tries again
    } finally {
      _busy = false;
    }
  }

  List<({String id, String name})> get _signals => [
    for (final s in (d.preset?['signals'] as List? ?? const []))
      if (s is Map) (id: '${s['id']}', name: '${s['name'] ?? s['id']}'),
  ];

  List<String> get _images => [
    for (final im in (d.preset?['images'] as List? ?? const []))
      if (im is Map) '${im['name']}',
  ];

  List<int>? get _seg {
    final from = int.tryParse(_segFrom.text) ?? 0;
    final len = int.tryParse(_segLen.text) ?? 0;
    return from == 0 && len == 0 ? null : [from, len];
  }

  Future<void> _makeBase() async {
    final p = Map<String, dynamic>.from(d.preset ?? {});
    final pins = [
      for (final e in (p['pins'] as List? ?? const []))
        if (e is Map) Map<String, dynamic>.from(e),
    ];
    for (final e in pins) {
      final g = e['gpio'];
      if (g == widget.gpio ||
          (g is List && g.isNotEmpty && g.first == widget.gpio)) {
        e['fx'] = Map<String, dynamic>.from(_fx);
      }
    }
    p['pins'] = pins;
    await d.setPreset(p);
    await d.ledClear(widget.gpio);
  }

  // ---------------------------------------------------------------- drawing

  String _hex(List<Color> px) =>
      [for (final c in px) colorHex(c).substring(1)].join();

  void _queueSend() {
    if (!_liveDraw) return;
    _sendTimer ??= Timer(const Duration(milliseconds: 80), () {
      _sendTimer = null;
      final c = _canvas;
      if (c != null && d.online) {
        d.ledPixels(widget.gpio, _hex(c)).catchError((_) {});
      }
    });
  }

  void _paint(int i) {
    final c = _canvas;
    if (c == null || i < 0 || i >= c.length) return;
    final col = hexColor(_brush);
    if (c[i] == col) return;
    setState(() => c[i] = col);
    _queueSend();
  }

  Future<void> _saveImage() async {
    final c = _canvas;
    final f = _frame;
    if (c == null || f == null) return;
    final name = TextEditingController(text: 'картинка${_images.length + 1}');
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Сохранить картинку в пресет'),
        content: TextField(
          controller: name,
          autofocus: true,
          maxLength: 23,
          decoration: const InputDecoration(labelText: 'Название'),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Сохранить'),
          ),
        ],
      ),
    );
    if (ok != true || name.text.trim().isEmpty) return;
    // stored row by row, top-left first (matrix layout, not the wiring order)
    final w = f.isMatrix ? f.width : f.count, h = f.isMatrix ? f.height : 1;
    final px = StringBuffer();
    for (var y = 0; y < h; y++) {
      for (var x = 0; x < w; x++) {
        px.write(colorHex(c[f.isMatrix ? f.index(x, y) : x]).substring(1));
      }
    }
    await widget.run(() async {
      final p = Map<String, dynamic>.from(d.preset ?? {});
      final imgs = [
        for (final e in (p['images'] as List? ?? const []))
          if (e is Map && e['name'] != name.text.trim()) e,
      ];
      imgs.add({'name': name.text.trim(), 'w': w, 'h': h, 'px': px.toString()});
      p['images'] = imgs;
      await d.setPreset(p);
    }, 'Картинка «${name.text.trim()}» сохранена в пресет');
  }

  // ---------------------------------------------------------------- UI

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final f = _frame;
    final entry = _pinEntry();
    final title = '${entry?['label'] ?? 'Лента'} · GPIO${widget.gpio}';
    return SectionCard(
      title: title,
      icon: f?.isMatrix == true ? Icons.grid_on : Icons.linear_scale,
      trailing: f?.live == true
          ? TextButton.icon(
              onPressed: () => widget.run(() => d.ledClear(widget.gpio)),
              icon: const Icon(Icons.layers_clear, size: 18),
              label: const Text('Убрать живое'),
            )
          : null,
      child: f == null
          ? const LinearProgressIndicator()
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  '${f.isMatrix ? 'Матрица ${f.width}×${f.height}' : 'Лента'} · ${f.count} светодиодов · '
                  '${f.live ? 'сейчас живой слой из приложения' : 'работает пресет'}',
                  style: t.textTheme.bodySmall,
                ),
                const SizedBox(height: 8),
                _grid(f, _tab == 1 ? _canvas! : f.px, draw: _tab == 1),
                const SizedBox(height: 8),
                SegmentedButton<int>(
                  segments: const [
                    ButtonSegment(
                      value: 0,
                      icon: Icon(Icons.auto_awesome),
                      label: Text('Эффекты'),
                    ),
                    ButtonSegment(
                      value: 1,
                      icon: Icon(Icons.brush),
                      label: Text('Рисование'),
                    ),
                  ],
                  selected: {_tab},
                  onSelectionChanged: (s) => setState(() => _tab = s.first),
                ),
                const SizedBox(height: 8),
                if (_tab == 0) _effects(f) else _drawTools(f),
              ],
            ),
    );
  }

  Widget _grid(LedFrame f, List<Color> px, {required bool draw}) {
    final cols = f.isMatrix ? f.width : (f.count < 16 ? f.count : 16);
    final rows = f.isMatrix ? f.height : (f.count / cols).ceil();
    int indexAt(int x, int y) => f.isMatrix ? f.index(x, y) : y * cols + x;
    return LayoutBuilder(
      builder: (context, box) {
        final cell = ((box.maxWidth.clamp(0, 420)) / cols).clamp(8.0, 40.0);
        void hit(Offset o) {
          final x = (o.dx / cell).floor(), y = (o.dy / cell).floor();
          if (x < 0 || y < 0 || x >= cols || y >= rows) return;
          _paint(indexAt(x, y));
        }

        final grid = SizedBox(
          width: cell * cols,
          height: cell * rows,
          child: CustomPaint(
            painter: _LedPainter(px, cols, rows, cell, indexAt),
          ),
        );
        if (!draw) return grid;
        return GestureDetector(
          onTapDown: (e) => hit(e.localPosition),
          onPanUpdate: (e) => hit(e.localPosition),
          child: grid,
        );
      },
    );
  }

  Widget _effects(LedFrame f) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        FxEditor(
          fx: _fx,
          onChanged: () => setState(() {}),
          signals: _signals,
          images: _images,
          matrix: f.isMatrix,
        ),
        Row(
          children: [
            Expanded(
              child: TextField(
                controller: _segFrom,
                keyboardType: TextInputType.number,
                decoration: const InputDecoration(
                  labelText: 'С светодиода',
                  isDense: true,
                ),
              ),
            ),
            const SizedBox(width: 12),
            Expanded(
              child: TextField(
                controller: _segLen,
                keyboardType: TextInputType.number,
                decoration: const InputDecoration(
                  labelText: 'Сколько (пусто = все)',
                  isDense: true,
                ),
              ),
            ),
          ],
        ),
        const SizedBox(height: 10),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            FilledButton.icon(
              onPressed: d.online
                  ? () => widget.run(
                      () => d.led(widget.gpio, Map.of(_fx), seg: _seg),
                    )
                  : null,
              icon: const Icon(Icons.play_arrow),
              label: const Text('Показать сейчас'),
            ),
            OutlinedButton.icon(
              onPressed: d.online
                  ? () => widget.run(
                      _makeBase,
                      'Эффект сохранён в пресет как основной',
                    )
                  : null,
              icon: const Icon(Icons.push_pin),
              label: const Text('Сделать основным'),
            ),
          ],
        ),
      ],
    );
  }

  Widget _drawTools(LedFrame f) {
    final t = Theme.of(context);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Wrap(
          spacing: 8,
          runSpacing: 4,
          crossAxisAlignment: WrapCrossAlignment.center,
          children: [
            ColorField(
              label: 'Кисть',
              value: _brush,
              onChanged: (v) => setState(() => _brush = v),
            ),
            IconButton(
              tooltip: 'Ластик (чёрный = прозрачный)',
              icon: const Icon(Icons.auto_fix_normal),
              isSelected: _brush == '#000000',
              onPressed: () => setState(() => _brush = '#000000'),
            ),
            IconButton(
              tooltip: 'Залить всё кистью',
              icon: const Icon(Icons.format_color_fill),
              onPressed: () {
                setState(
                  () => _canvas = List.filled(f.count, hexColor(_brush)),
                );
                _queueSend();
              },
            ),
            IconButton(
              tooltip: 'Очистить',
              icon: const Icon(Icons.delete_sweep),
              onPressed: () {
                setState(() => _canvas = List.filled(f.count, Colors.black));
                _queueSend();
              },
            ),
            IconButton(
              tooltip: 'Взять то, что сейчас на ленте',
              icon: const Icon(Icons.content_copy),
              onPressed: () => setState(() => _canvas = List.of(f.px)),
            ),
          ],
        ),
        SwitchListTile(
          contentPadding: EdgeInsets.zero,
          dense: true,
          value: _liveDraw,
          onChanged: (v) => setState(() => _liveDraw = v),
          title: const Text('Рисовать сразу на ленте'),
          subtitle: Text(
            'рисунок ложится поверх эффектов, пока не нажать «Убрать живое»',
            style: t.textTheme.bodySmall,
          ),
        ),
        Wrap(
          spacing: 8,
          children: [
            if (!_liveDraw)
              FilledButton.icon(
                onPressed: () =>
                    widget.run(() => d.ledPixels(widget.gpio, _hex(_canvas!))),
                icon: const Icon(Icons.send),
                label: const Text('Отправить'),
              ),
            OutlinedButton.icon(
              onPressed: _saveImage,
              icon: const Icon(Icons.save),
              label: const Text('Сохранить как картинку'),
            ),
          ],
        ),
      ],
    );
  }
}

class _LedPainter extends CustomPainter {
  _LedPainter(this.px, this.cols, this.rows, this.cell, this.indexAt);

  final List<Color> px;
  final int cols, rows;
  final double cell;
  final int Function(int x, int y) indexAt;

  @override
  void paint(Canvas canvas, Size size) {
    final bg = Paint()..color = const Color(0xFF111111);
    canvas.drawRRect(
      RRect.fromRectAndRadius(Offset.zero & size, const Radius.circular(6)),
      bg,
    );
    for (var y = 0; y < rows; y++) {
      for (var x = 0; x < cols; x++) {
        final i = indexAt(x, y);
        if (i >= px.length) continue;
        final c = px[i];
        final center = Offset((x + 0.5) * cell, (y + 0.5) * cell);
        final lit = (c.r + c.g + c.b) > 0.02;
        if (lit) {
          canvas.drawCircle(
            center,
            cell * 0.48,
            Paint()..color = c.withValues(alpha: 0.35),
          );
        }
        canvas.drawCircle(
          center,
          cell * 0.34,
          Paint()..color = lit ? c : const Color(0xFF2A2A2A),
        );
      }
    }
  }

  @override
  bool shouldRepaint(_LedPainter old) => true;
}
