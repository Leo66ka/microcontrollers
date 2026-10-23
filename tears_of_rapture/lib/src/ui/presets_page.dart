import 'package:flutter/material.dart';

import '../device.dart';
import '../preset_store.dart';
import '../registry.dart';
import 'preset_actions.dart';

/// Library of board presets on this device: small JSON files. Import many at
/// once, export one or all, apply to any controller with the rapture sandbox.
class PresetsView extends StatefulWidget {
  const PresetsView({super.key, required this.registry});

  final DeviceRegistry registry;

  @override
  State<PresetsView> createState() => _PresetsViewState();
}

class _PresetsViewState extends State<PresetsView> {
  List<SavedPreset>? _list;
  final _info = <String, ({int pins, int signals, int modules})>{};

  @override
  void initState() {
    super.initState();
    _reload();
  }

  Future<void> _reload() async {
    final l = await PresetStore.list();
    for (final p in l) {
      try {
        final j = await PresetStore.load(p);
        int n(String k) => (j[k] as List?)?.length ?? 0;
        _info[p.name] = (
          pins: n('pins'),
          signals: n('signals'),
          modules: n('modules'),
        );
      } catch (_) {}
    }
    if (mounted) setState(() => _list = l);
  }

  Future<void> _import() async {
    await importPresetFiles(context);
    _reload();
  }

  Future<void> _export(List<SavedPreset> which) =>
      exportPresets(context, which);

  // ---------------------------------------------------------------- apply

  Future<void> _apply(SavedPreset p) async {
    final boards = [
      for (final d in widget.registry.sorted)
        if (d.isRapture) d,
    ];
    final d = await showDialog<PumpDevice>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text('«${p.name}» → контроллер'),
        content: SizedBox(
          width: 420,
          child: boards.isEmpty
              ? const Text(
                  'Нет контроллеров с песочницей rapture. Прошейте rapture во вкладке «Программы».',
                )
              : Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    const Text(
                      'Пресет заменит всё, что сейчас настроено на плате. Плата проверит его '
                      'целиком и откажется, если что-то не подходит (например, пин другой платы).',
                    ),
                    const SizedBox(height: 8),
                    for (final b in boards)
                      ListTile(
                        dense: true,
                        contentPadding: EdgeInsets.zero,
                        leading: Icon(
                          b.online
                              ? Icons.developer_board
                              : Icons.developer_board_off,
                        ),
                        title: Text(b.name),
                        subtitle: Text(
                          b.online
                              ? 'на связи · пресет сейчас «${b.rapture?.preset ?? '?'}»'
                              : 'нет связи',
                        ),
                        enabled: b.online,
                        onTap: () => Navigator.pop(ctx, b),
                      ),
                  ],
                ),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Отмена'),
          ),
        ],
      ),
    );
    if (d == null || !mounted) return;
    await applyPreset(context, d, p);
  }

  Future<void> _rename(SavedPreset p) async {
    final ctl = TextEditingController(text: p.name);
    final n = await showDialog<String>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Переименовать'),
        content: TextField(
          controller: ctl,
          autofocus: true,
          onSubmitted: (v) => Navigator.pop(ctx, v),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, ctl.text),
            child: const Text('Готово'),
          ),
        ],
      ),
    );
    if (n == null || n.trim().isEmpty || n.trim() == p.name) return;
    await PresetStore.rename(p, n);
    _reload();
  }

  Future<void> _delete(SavedPreset p) async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text('Удалить «${p.name}»?'),
        content: const Text(
          'Только из приложения; на платах ничего не изменится.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Удалить'),
          ),
        ],
      ),
    );
    if (ok != true) return;
    await PresetStore.delete(p);
    _reload();
  }

  // ---------------------------------------------------------------- UI

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final l = _list;
    return ListView(
      padding: const EdgeInsets.all(16),
      children: [
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            FilledButton.icon(
              onPressed: _import,
              icon: const Icon(Icons.file_open),
              label: const Text('Импорт файлов'),
            ),
            OutlinedButton.icon(
              onPressed: l == null || l.isEmpty ? null : () => _export(l),
              icon: const Icon(Icons.ios_share),
              label: const Text('Экспорт всех'),
            ),
          ],
        ),
        const SizedBox(height: 8),
        Text(
          'Пресет — это сборка песочницы: пины, сигналы, модули, картинки. Маленький файл .json: '
          'можно выбрать сразу много, применить к любой плате с rapture, передать другу. '
          'Свой текущий набор платы сохраняйте в «Конструкторе» → «Сохранить в мои пресеты».',
          style: t.textTheme.bodySmall,
        ),
        const SizedBox(height: 12),
        if (l == null) const LinearProgressIndicator(),
        if (l != null && l.isEmpty)
          Padding(
            padding: const EdgeInsets.all(24),
            child: Text(
              'Пресетов пока нет',
              textAlign: TextAlign.center,
              style: t.textTheme.bodyLarge,
            ),
          ),
        for (final p in l ?? const <SavedPreset>[])
          Card(
            child: ListTile(
              leading: const Icon(Icons.bookmark),
              title: Text(p.name),
              subtitle: Text(
                [
                  if (_info[p.name] != null)
                    'пинов ${_info[p.name]!.pins} · сигналов ${_info[p.name]!.signals} · модулей ${_info[p.name]!.modules}',
                  '${p.modified.day.toString().padLeft(2, '0')}.${p.modified.month.toString().padLeft(2, '0')}.${p.modified.year}',
                ].join('\n'),
              ),
              isThreeLine: _info[p.name] != null,
              onTap: () => _apply(p),
              trailing: PopupMenuButton<String>(
                onSelected: (v) {
                  if (v == 'apply') _apply(p);
                  if (v == 'export') _export([p]);
                  if (v == 'rename') _rename(p);
                  if (v == 'delete') _delete(p);
                },
                itemBuilder: (_) => const [
                  PopupMenuItem(
                    value: 'apply',
                    child: Text('Применить к контроллеру…'),
                  ),
                  PopupMenuItem(value: 'export', child: Text('Экспорт файла…')),
                  PopupMenuItem(value: 'rename', child: Text('Переименовать')),
                  PopupMenuItem(value: 'delete', child: Text('Удалить')),
                ],
              ),
            ),
          ),
      ],
    );
  }
}
