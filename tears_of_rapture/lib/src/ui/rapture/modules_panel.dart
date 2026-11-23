import 'dart:convert';

import 'package:flutter/material.dart';

import '../../device.dart';
import '../../rapture_models.dart';
import '../../zap_models.dart' show InverterLink;
import '../widgets.dart';
import '../zap_view.dart' show RunJob;
import 'icons.dart';

/// Live modules of a modular board: outputs, problems, actions.
class ModulesPanel extends StatelessWidget {
  const ModulesPanel({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunJob run;

  @override
  Widget build(BuildContext context) {
    final mods = device.rapture?.modules ?? const <RModule>[];
    if (mods.isEmpty) return const SizedBox.shrink();
    return SectionCard(
      title: 'Модули',
      icon: Icons.extension,
      child: Column(
        children: [
          for (final m in mods)
            _ModuleTile(
              device: device,
              m: m,
              ty: device.hw?.modType(m.type),
              run: run,
            ),
        ],
      ),
    );
  }
}

class _ModuleTile extends StatelessWidget {
  const _ModuleTile({
    required this.device,
    required this.m,
    required this.ty,
    required this.run,
  });

  final PumpDevice device;
  final RModule m;
  final ModType? ty;
  final RunJob run;

  String _fmt(dynamic v) {
    if (v is bool) return v ? 'да' : 'нет';
    if (v is num) {
      if (v == v.roundToDouble() && v.abs() < 1e9) return '${v.toInt()}';
      return v.toStringAsFixed(v.abs() < 10 ? 2 : 1);
    }
    return '$v';
  }

  Future<void> _action(BuildContext context, ModAction a) async {
    final args = <String, dynamic>{};
    if (a.args.isNotEmpty) {
      final ok = await showDialog<bool>(
        context: context,
        builder: (_) => _ArgsDialog(action: a, args: args),
      );
      if (ok != true) return;
    }
    await run(() async {
      final r = await device.command(
        'mod',
        args: {'module': m.id, 'action': a.name, ...args},
      );
      if (r is Map && !r.containsKey('outs') && r is! List && context.mounted) {
        showDialog(
          context: context,
          builder: (_) => AlertDialog(
            title: Text(a.label),
            content: SelectableText(_pretty(r)),
            actions: [
              TextButton(
                onPressed: () => Navigator.pop(context),
                child: const Text('OK'),
              ),
            ],
          ),
        );
      }
    }, '${m.name}: ${a.label}');
  }

  static String _pretty(dynamic r) {
    if (r is Map && r['found'] is List) return (r['found'] as List).join('\n');
    return const JsonEncoder.withIndent('  ').convert(r);
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final problem = m.problem;
    final info = {...m.info}..remove('error');
    // inverter: the COM-port state in words instead of a raw map
    final link = m.type == 'inverter' && info['link'] is Map
        ? InverterLink.fromJson(
            (info.remove('link') as Map).cast<String, dynamic>(),
          )
        : null;
    // inverter in "remote" mode: the link to the board with the COM port
    final remote = m.type == 'inverter' && info['remote'] is Map
        ? (info.remove('remote') as Map)
        : null;
    final packet = m.type == 'inverter' ? info.remove('packet') : null;
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 6),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(
                iconFor(
                  m.icon.isNotEmpty ? m.icon : (ty?.icon ?? ''),
                  fallback: Icons.extension,
                ),
                size: 20,
              ),
              const SizedBox(width: 8),
              Expanded(
                child: Text(
                  m.name.isNotEmpty ? m.name : m.id,
                  style: t.textTheme.titleSmall,
                ),
              ),
              Text(ty?.name ?? m.type, style: t.textTheme.bodySmall),
            ],
          ),
          if (problem.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(left: 28, top: 2),
              child: Text(
                problem,
                style: t.textTheme.bodySmall?.copyWith(
                  color: t.colorScheme.error,
                ),
              ),
            ),
          Padding(
            padding: const EdgeInsets.only(left: 28, top: 4),
            child: Wrap(
              spacing: 6,
              runSpacing: 4,
              children: [
                for (final e in m.outs.entries)
                  Chip(
                    visualDensity: VisualDensity.compact,
                    // inverter "frames" is a count: lit while fresh data comes
                    backgroundColor:
                        e.value == true ||
                            (m.type == 'inverter' &&
                                e.key == 'frames' &&
                                m.info['ok'] == true)
                        ? t.colorScheme.primaryContainer
                        : null,
                    label: Text(
                      '${ty?.out(e.key)?.label ?? e.key}: ${_fmt(e.value)}',
                    ),
                  ),
              ],
            ),
          ),
          if (link != null)
            Padding(
              padding: const EdgeInsets.only(left: 28, top: 4),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    'COM-порт: ${link.title}'
                    '${link.protocol >= 0 ? ' · PI${link.protocol}' : ''}',
                    style: t.textTheme.bodySmall?.copyWith(
                      fontWeight: FontWeight.w600,
                      color: link.good ? null : t.colorScheme.error,
                    ),
                  ),
                  if (!link.good && link.hint.isNotEmpty)
                    Text(link.hint, style: t.textTheme.bodySmall),
                  Text(
                    'запросов ${link.queries}, без ответа ${link.noReply}, '
                    'принято байт ${link.rxBytes}, других ответов ${link.otherFrames}'
                    '${link.lastRxHex.isNotEmpty ? '\nпоследние байты: ${link.lastRxHex}' : ''}',
                    style: t.textTheme.bodySmall?.copyWith(
                      fontFamily: 'monospace',
                    ),
                  ),
                ],
              ),
            ),
          if (remote != null)
            Padding(
              padding: const EdgeInsets.only(left: 28, top: 4),
              child: Text(
                'Пакеты с другой платы: '
                '${remote['online'] == true ? 'связь есть' : 'нет связи'}'
                '${remote['via'] is String && remote['via'] != '—' ? ' · ${remote['via']}' : ''}'
                '${(remote['age_s'] is num && remote['age_s'] >= 0) ? ' · ${remote['age_s']} с назад' : ''}'
                '${remote['error'] is String ? '\n${remote['error']}' : ''}',
                style: t.textTheme.bodySmall?.copyWith(
                  fontWeight: FontWeight.w600,
                  color: remote['online'] == true
                      ? null
                      : t.colorScheme.error,
                ),
              ),
            ),
          if (packet is String && packet.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(left: 28, top: 4),
              child: SelectableText(
                'Последний пакет: $packet',
                style: t.textTheme.bodySmall?.copyWith(
                  fontFamily: 'monospace',
                ),
              ),
            ),
          if (info.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(left: 28, top: 4),
              child: Text(
                [
                  for (final e in info.entries)
                    if (e.value is List)
                      '${e.key}: ${(e.value as List).isEmpty ? '—' : '\n  ${(e.value as List).join('\n  ')}'}'
                    else
                      '${e.key}: ${_fmt(e.value)}',
                ].join('\n'),
                style: t.textTheme.bodySmall?.copyWith(fontFamily: 'monospace'),
              ),
            ),
          if ((ty?.actions ?? const []).isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(left: 22, top: 2),
              child: Wrap(
                spacing: 4,
                children: [
                  for (final a in ty!.actions)
                    TextButton(
                      onPressed: device.online
                          ? () => _action(context, a)
                          : null,
                      child: Text(a.label),
                    ),
                ],
              ),
            ),
          const Divider(height: 12),
        ],
      ),
    );
  }
}

class _ArgsDialog extends StatelessWidget {
  const _ArgsDialog({required this.action, required this.args});

  final ModAction action;
  final Map<String, dynamic> args;

  @override
  Widget build(BuildContext context) {
    for (final p in action.args) {
      args.putIfAbsent(p.key, () => p.def);
    }
    return AlertDialog(
      title: Text(action.label),
      content: SizedBox(
        width: 380,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            for (final p in action.args)
              TextFormField(
                initialValue: p.def == null ? '' : '${p.def}',
                keyboardType: p.kind == 'text'
                    ? TextInputType.text
                    : const TextInputType.numberWithOptions(
                        decimal: true,
                        signed: true,
                      ),
                decoration: InputDecoration(
                  labelText: p.label,
                  suffixText: p.unit.isEmpty ? null : p.unit,
                ),
                onChanged: (v) {
                  final x = v.replaceAll(',', '.').trim();
                  args[p.key] = p.kind == 'text'
                      ? v
                      : p.kind == 'int'
                      ? (int.tryParse(x) ?? num.tryParse(x)?.round())
                      : num.tryParse(x);
                },
              ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context, false),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: () => Navigator.pop(context, true),
          child: const Text('Выполнить'),
        ),
      ],
    );
  }
}
