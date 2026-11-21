import 'package:flutter/material.dart';

/// Round pump indicator: green = running, red = fault, grey = offline/off.
class PumpDot extends StatelessWidget {
  const PumpDot({
    super.key,
    required this.on,
    required this.fault,
    required this.online,
    this.size = 24,
    this.icon = Icons.water_drop,
  });

  final IconData icon;

  final bool on;
  final bool fault;
  final bool online;
  final double size;

  @override
  Widget build(BuildContext context) {
    final cs = Theme.of(context).colorScheme;
    final color = !online
        ? cs.outlineVariant
        : fault
        ? cs.error
        : on
        ? const Color(0xFF2ECC71)
        : cs.surfaceContainerHighest;
    return AnimatedContainer(
      duration: const Duration(milliseconds: 250),
      width: size,
      height: size,
      decoration: BoxDecoration(
        shape: BoxShape.circle,
        color: color,
        border: Border.all(color: cs.outline.withValues(alpha: 0.4)),
        boxShadow: on && online
            ? [
                BoxShadow(
                  color: color.withValues(alpha: 0.6),
                  blurRadius: size / 2,
                ),
              ]
            : null,
      ),
      child: Icon(
        icon,
        size: size * 0.55,
        color: on && online ? Colors.white : cs.onSurfaceVariant,
      ),
    );
  }
}

class LinkChip extends StatelessWidget {
  const LinkChip({super.key, required this.label, required this.active});

  final String label;
  final bool active;

  @override
  Widget build(BuildContext context) {
    final cs = Theme.of(context).colorScheme;
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 2),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(20),
        color: active ? cs.primaryContainer : Colors.transparent,
        border: Border.all(color: active ? cs.primary : cs.outlineVariant),
      ),
      child: Text(
        label,
        style: Theme.of(context).textTheme.labelSmall
            ?.copyWith(color: active ? cs.onPrimaryContainer : cs.outline),
      ),
    );
  }
}

class SectionCard extends StatelessWidget {
  const SectionCard({
    super.key,
    required this.title,
    required this.child,
    this.trailing,
    this.icon,
  });

  final String title;
  final Widget child;
  final Widget? trailing;
  final IconData? icon;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return Card(
      child: Padding(
        padding: const EdgeInsets.all(16),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                if (icon != null) ...[
                  Icon(icon, size: 20, color: t.colorScheme.primary),
                  const SizedBox(width: 8),
                ],
                Expanded(child: Text(title, style: t.textTheme.titleMedium)),
                ?trailing,
              ],
            ),
            const SizedBox(height: 12),
            child,
          ],
        ),
      ),
    );
  }
}

/// Label on the left, value on the right.
class KV extends StatelessWidget {
  const KV(this.k, this.v, {super.key, this.color});

  final String k;
  final String v;
  final Color? color;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 3),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Expanded(
            flex: 5,
            child: Text(
              k,
              style: t.textTheme.bodyMedium?.copyWith(
                color: t.colorScheme.onSurfaceVariant,
              ),
            ),
          ),
          Expanded(
            flex: 6,
            child: SelectableText(
              v,
              style: t.textTheme.bodyMedium?.copyWith(color: color),
            ),
          ),
        ],
      ),
    );
  }
}

/// Small "LED" for an input pin.
class InputLamp extends StatelessWidget {
  const InputLamp({
    super.key,
    required this.pin,
    required this.title,
    required this.active,
    required this.text,
  });

  final int pin;
  final String title;
  final bool active;
  final String text;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final cs = t.colorScheme;
    return Container(
      width: 170,
      padding: const EdgeInsets.all(12),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(12),
        color: active
            ? cs.tertiaryContainer
            : cs.surfaceContainerHighest.withValues(alpha: 0.5),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Container(
                width: 10,
                height: 10,
                decoration: BoxDecoration(
                  shape: BoxShape.circle,
                  color: active ? cs.tertiary : cs.outlineVariant,
                ),
              ),
              const SizedBox(width: 6),
              Text('GPIO$pin', style: t.textTheme.labelSmall),
            ],
          ),
          const SizedBox(height: 6),
          Text(title, style: t.textTheme.bodySmall),
          Text(text, style: t.textTheme.titleSmall),
        ],
      ),
    );
  }
}

void showError(BuildContext context, Object e) {
  ScaffoldMessenger.of(context).showSnackBar(
    SnackBar(
      content: Text('$e'),
      backgroundColor: Theme.of(context).colorScheme.error,
    ),
  );
}

void showInfo(BuildContext context, String text) {
  ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(text)));
}

/// Text field menu: on iPhone the system one (its «Вставить» always works and
/// does not run into iOS paste protection), elsewhere Flutter's own.
Widget nativeTextMenu(BuildContext context, EditableTextState state) {
  if (SystemContextMenu.isSupported(context)) {
    return SystemContextMenu.editableText(editableTextState: state);
  }
  return AdaptiveTextSelectionToolbar.editableText(editableTextState: state);
}
