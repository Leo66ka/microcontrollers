import 'dart:convert';

import 'package:flutter/material.dart';

import '../../device.dart';
import '../../preset_store.dart';
import '../preset_actions.dart';
import '../widgets.dart';
import '../zap_view.dart' show RunJob;

/// Preset header of a controller, like a plugin window in Logic Pro:
/// ◀ name ▾ ▶, modified dot, save / save as / export / import / revert.
class PresetBar extends StatefulWidget {
  const PresetBar({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunJob run;

  @override
  State<PresetBar> createState() => _PresetBarState();
}

class _PresetBarState extends State<PresetBar> {
  PumpDevice get d => widget.device;
  List<SavedPreset> _lib = const [];
  String?
  _savedJson; // library copy of the board's preset (same name), for "modified"
  String _savedFor = '';

  @override
  void initState() {
    super.initState();
    _reload();
  }

  Future<void> _reload() async {
    List<SavedPreset> l;
    try {
      l = await PresetStore.list();
    } catch (_) {
      l = []; // no storage (tests) or it failed: the bar still works
    }
    l.sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
    if (!mounted) return;
    setState(() {
      _lib = l;
      _savedFor = '';
    });
  }

  String get _name => '${d.preset?['name'] ?? d.rapture?.preset ?? ''}';

  SavedPreset? get _current => _lib.where((p) => p.name == _name).firstOrNull;

  /// Board preset vs the library copy with the same name (without "name").
  bool get _modified {
    final cur = _current;
    if (cur == null || d.preset == null) return false;
    if (_savedFor != cur.file.path) {
      _savedFor = cur.file.path;
      PresetStore.load(cur)
          .then((j) {
            if (mounted) setState(() => _savedJson = _norm(j));
          })
          .catchError((_) {});
      return false;
    }
    return _savedJson != null && _savedJson != _norm(d.preset!);
  }

  static String _norm(Map<String, dynamic> j) =>
      jsonEncode({...j}..remove('name'));

  // ---------------------------------------------------------------- actions

  Future<void> _apply(SavedPreset p) async {
    await widget.run(() async {
      await applyPreset(context, d, p);
    });
    _reload();
  }

  void _step(int dir) {
    if (_lib.isEmpty) return;
    final i = _lib.indexWhere((p) => p.name == _name);
    final n = i < 0
        ? (dir > 0 ? 0 : _lib.length - 1)
        : (i + dir + _lib.length) % _lib.length;
    _apply(_lib[n]);
  }

  Future<void> _save({bool asNew = false}) async {
    final p = d.preset;
    if (p == null) return;
    var name = _name.isEmpty ? 'Пресет' : _name;
    if (asNew || _current == null) {
      final n = await askPresetName(context, name);
      if (n == null || n.trim().isEmpty) return;
      name = n.trim();
    }
    await PresetStore.save(name, p);
    // the board's preset carries the name it was saved under
    if (name != _name) {
      await widget.run(
        () => d.applyPresetChanges(p, {...p, 'name': name}).then((_) {}),
      );
    }
    _savedFor = '';
    await _reload();
    if (mounted) showInfo(context, 'Сохранено в пресеты: $name');
  }

  Future<void> _export() async {
    final p = d.preset;
    if (p == null) return;
    // the board's current state, also when it is not saved yet
    final s = await PresetStore.save(_name.isEmpty ? d.name : _name, p);
    await _reload();
    if (mounted) await exportPresets(context, [s]);
  }

  Future<void> _import() async {
    final added = await importPresetFiles(context);
    await _reload();
    if (added.length == 1 && mounted) {
      final p = _lib.where((x) => x.name == added.first).firstOrNull;
      if (p == null) return;
      final go = await showDialog<bool>(
        context: context,
        builder: (ctx) => AlertDialog(
          title: Text('Применить «${p.name}»?'),
          content: Text('Сейчас на ${d.name} — «$_name».'),
          actions: [
            TextButton(
              onPressed: () => Navigator.pop(ctx, false),
              child: const Text('Только добавить'),
            ),
            FilledButton(
              onPressed: () => Navigator.pop(ctx, true),
              child: const Text('Применить'),
            ),
          ],
        ),
      );
      if (go == true) _apply(p);
    }
  }

  /// New name: the library copy and the board's preset both get it.
  Future<void> _rename() async {
    final p = d.preset;
    if (p == null) return;
    final n = await askPresetName(context, _name, title: 'Переименовать');
    if (n == null || n.trim().isEmpty || n.trim() == _name) return;
    final name = n.trim();
    final cur = _current;
    if (cur != null) await PresetStore.rename(cur, name);
    await widget.run(
      () => d.applyPresetChanges(p, {...p, 'name': name}).then((_) {}),
      'Переименован: $name',
    );
    _reload();
  }

  /// Removes the library copy; the board keeps working with it.
  Future<void> _delete() async {
    final cur = _current;
    if (cur == null) return;
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text('Удалить «${cur.name}» из библиотеки?'),
        content: Text(
          '${d.name} продолжит работать с этой сборкой, удалится только сохранённый пресет.',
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
    await PresetStore.delete(cur);
    await _reload();
    if (mounted) showInfo(context, 'Удалён из библиотеки: ${cur.name}');
  }

  Future<void> _revert() async {
    final prev = presetUndo[d.id];
    if (prev == null) return;
    await widget.run(() async {
      final now = d.preset;
      await d.setPreset(prev);
      if (now != null) presetUndo[d.id] = now; // revert again = back
    }, 'Вернул «${prev['name'] ?? 'предыдущий'}»');
  }

  // ---------------------------------------------------------------- UI

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final can = d.online && d.preset != null;
    final modified = _modified;
    return Card(
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 2),
        child: Row(
          children: [
            IconButton(
              tooltip: 'Предыдущий пресет',
              icon: const Icon(Icons.chevron_left),
              onPressed: can && _lib.isNotEmpty ? () => _step(-1) : null,
            ),
            Expanded(
              child: PopupMenuButton<SavedPreset>(
                tooltip: 'Пресеты',
                enabled: can,
                onOpened: _reload,
                onSelected: _apply,
                itemBuilder: (_) => _lib.isEmpty
                    ? [
                        const PopupMenuItem(
                          enabled: false,
                          child: Text(
                            'В библиотеке пусто: «Сохранить» или «Импорт»',
                          ),
                        ),
                      ]
                    : [
                        for (final p in _lib)
                          CheckedPopupMenuItem(
                            value: p,
                            checked: p.name == _name,
                            child: Text(p.name),
                          ),
                      ],
                child: Padding(
                  padding: const EdgeInsets.symmetric(vertical: 10),
                  child: Row(
                    mainAxisAlignment: MainAxisAlignment.center,
                    children: [
                      Flexible(
                        child: Text(
                          _name.isEmpty ? 'без имени' : _name,
                          overflow: TextOverflow.ellipsis,
                          style: t.textTheme.titleMedium,
                        ),
                      ),
                      if (modified)
                        Padding(
                          padding: const EdgeInsets.only(left: 6),
                          child: Tooltip(
                            message: 'Изменён: отличается от сохранённого',
                            child: Icon(
                              Icons.circle,
                              size: 8,
                              color: t.colorScheme.tertiary,
                            ),
                          ),
                        ),
                      const Icon(Icons.arrow_drop_down),
                    ],
                  ),
                ),
              ),
            ),
            IconButton(
              tooltip: 'Следующий пресет',
              icon: const Icon(Icons.chevron_right),
              onPressed: can && _lib.isNotEmpty ? () => _step(1) : null,
            ),
            IconButton(
              tooltip: _current == null
                  ? 'Сохранить в пресеты'
                  : 'Сохранить (перезаписать «$_name»)',
              icon: const Icon(Icons.save),
              onPressed: can ? _save : null,
            ),
            PopupMenuButton<String>(
              tooltip: 'Ещё',
              enabled: d.preset != null,
              onSelected: (v) {
                if (v == 'save_as') _save(asNew: true);
                if (v == 'export') _export();
                if (v == 'import') _import();
                if (v == 'revert') _revert();
                if (v == 'rename') _rename();
                if (v == 'delete') _delete();
              },
              itemBuilder: (_) => [
                const PopupMenuItem(
                  value: 'save_as',
                  child: Text('Сохранить как…'),
                ),
                PopupMenuItem(
                  value: 'rename',
                  enabled: d.online,
                  child: const Text('Переименовать…'),
                ),
                PopupMenuItem(
                  value: 'delete',
                  enabled: _current != null,
                  child: const Text('Удалить из библиотеки…'),
                ),
                const PopupMenuItem(
                  value: 'export',
                  child: Text('Отправить / экспорт…'),
                ),
                const PopupMenuItem(
                  value: 'import',
                  child: Text('Импорт файлов…'),
                ),
                PopupMenuItem(
                  value: 'revert',
                  enabled: d.online && presetUndo[d.id] != null,
                  child: const Text('Вернуть предыдущий'),
                ),
              ],
            ),
          ],
        ),
      ),
    );
  }
}
