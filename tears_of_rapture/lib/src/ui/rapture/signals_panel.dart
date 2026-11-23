import 'package:flutter/material.dart';

import '../../device.dart';
import '../../rapture_models.dart';
import '../widgets.dart';
import '../zap_view.dart' show RunJob;
import 'icons.dart';

/// Main panel of a modular board: one tile per signal, switches for manual ones.
class SignalsPanel extends StatelessWidget {
  const SignalsPanel({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunJob run;

  Future<void> _editValue(BuildContext context, RSignal s) async {
    final c = TextEditingController(
      text: s.value.toStringAsFixed(s.decimals.clamp(0, 4)),
    );
    final v = await showDialog<double>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text(s.name),
        content: TextField(
          controller: c,
          autofocus: true,
          keyboardType: const TextInputType.numberWithOptions(
            decimal: true,
            signed: true,
          ),
          decoration: InputDecoration(suffixText: s.unit),
          onSubmitted: (x) =>
              Navigator.pop(ctx, double.tryParse(x.replaceAll(',', '.'))),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(
              ctx,
              double.tryParse(c.text.replaceAll(',', '.')),
            ),
            child: const Text('Задать'),
          ),
        ],
      ),
    );
    if (v != null) await run(() => device.setSignal(s.id, v));
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final st = device.rapture;
    final signals = st?.signals ?? const <RSignal>[];
    return SectionCard(
      title: st == null || st.preset.isEmpty ? 'Сигналы' : st.preset,
      icon: Icons.dashboard_customize,
      child: st == null
          ? const LinearProgressIndicator()
          : signals.isEmpty
          ? Text(
              'В пресете нет сигналов: добавьте их в «Конструкторе».',
              style: t.textTheme.bodySmall,
            )
          : LayoutBuilder(
              builder: (context, box) {
                final w = box.maxWidth < 420
                    ? box.maxWidth
                    : (box.maxWidth - 10) / 2;
                return Wrap(
                  spacing: 10,
                  runSpacing: 10,
                  children: [
                    for (final s in signals)
                      SizedBox(width: w, child: _tile(context, s)),
                  ],
                );
              },
            ),
    );
  }

  Widget _tile(BuildContext context, RSignal s) {
    final t = Theme.of(context);
    final active = s.isValue ? s.value != 0 : s.on;
    final color = active
        ? t.colorScheme.primary
        : t.colorScheme.onSurfaceVariant;
    return Container(
      padding: const EdgeInsets.fromLTRB(12, 8, 8, 8),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(12),
        color: active && !s.isValue
            ? t.colorScheme.primaryContainer.withValues(alpha: 0.6)
            : t.colorScheme.surfaceContainerHighest.withValues(alpha: 0.5),
      ),
      child: Row(
        children: [
          Icon(iconFor(s.icon), color: color),
          const SizedBox(width: 10),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  s.name,
                  style: t.textTheme.titleSmall,
                  overflow: TextOverflow.ellipsis,
                ),
                Text(
                  s.isValue
                      ? s.valueText
                      : '${s.valueText} · ${_srcText(s.src)}',
                  style: s.isValue
                      ? t.textTheme.titleMedium
                      : t.textTheme.bodySmall,
                ),
                if (s.packet != null)
                  SelectableText(
                    s.packet!,
                    style: t.textTheme.bodySmall?.copyWith(
                      fontFamily: 'monospace',
                    ),
                  ),
              ],
            ),
          ),
          if (s.settable && !s.isValue)
            Switch(
              value: s.on,
              onChanged: device.online
                  ? (v) => run(() => device.setSignal(s.id, v))
                  : null,
            )
          else if (s.settable)
            IconButton(
              tooltip: 'Задать значение',
              icon: const Icon(Icons.edit),
              onPressed: device.online ? () => _editValue(context, s) : null,
            ),
        ],
      ),
    );
  }

  static String _srcText(String src) => switch (src) {
    'pin' => 'с входа',
    'signal' => 'по условию',
    'module' => 'модуль',
    _ => 'вручную',
  };
}
