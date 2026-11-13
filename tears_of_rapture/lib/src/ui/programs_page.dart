import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:archive/archive.dart' show getCrc32;
import 'package:file_selector/file_selector.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../device.dart';
import '../link/link.dart';
import '../link/serial_link.dart';
import '../programs/flasher.dart';
import '../programs/library.dart';
import '../programs/toolchain.dart';
import '../registry.dart';
import 'widgets.dart';

/// "Программы" tab: firmware projects stored in the app.
class ProgramsView extends StatelessWidget {
  const ProgramsView({
    super.key,
    required this.library,
    required this.registry,
  });

  final ProgramLibrary library;
  final DeviceRegistry registry;

  Toolchain get toolchain => library.toolchain;

  /// Projects developed next to this app, if they are on this computer: (folder, title).
  List<(String, String)> get _devProjects {
    final home = Platform.environment['HOME'] ?? '';
    final base = '$home/Documents/ESP32/lolin s2 mini';
    return [
      (
        '$base/pump_controller',
        'Сохранить программу контроллера насоса в приложение',
      ),
      (
        '$base/zap_wizzarding',
        'Сохранить программу Zap Wizzarding (электричество, солнечные панели)',
      ),
    ].where((x) => Directory(x.$1).existsSync()).toList();
  }

  Future<void> _importFolder(BuildContext context, [String? path]) async {
    path ??= await getDirectoryPath(confirmButtonText: 'Добавить проект');
    if (path == null) return;
    try {
      final p = await library.importFolder(path);
      if (context.mounted) showInfo(context, 'Программа «${p.name}» добавлена');
    } catch (e) {
      if (context.mounted) showError(context, e);
    }
  }

  Future<void> _importZip(BuildContext context) async {
    const group = XTypeGroup(label: 'Проект', extensions: ['zip']);
    final f = await openFile(
      acceptedTypeGroups: [group],
      confirmButtonText: 'Импорт',
    );
    if (f == null) return;
    try {
      final p = await library.importZip(f.path);
      if (context.mounted) {
        showInfo(context, 'Программа «${p.name}» импортирована');
      }
    } catch (e) {
      if (context.mounted) showError(context, e);
    }
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return ListenableBuilder(
      listenable: Listenable.merge([library, toolchain]),
      builder: (context, _) {
        final devs = _devProjects
            .where((d) => !library.programs.any((p) => p.origin == d.$1))
            .toList();
        return ListView(
          padding: const EdgeInsets.all(16),
          children: [
            Wrap(
              spacing: 8,
              runSpacing: 8,
              crossAxisAlignment: WrapCrossAlignment.center,
              children: [
                FilledButton.icon(
                  onPressed: () => _importZip(context),
                  icon: const Icon(Icons.unarchive),
                  label: const Text('Импорт .zip'),
                ),
                OutlinedButton.icon(
                  onPressed: () => _importFolder(context),
                  icon: const Icon(Icons.create_new_folder),
                  label: const Text('Добавить из папки'),
                ),
                OutlinedButton.icon(
                  onPressed: () => showDialog(
                    context: context,
                    builder: (_) => _ToolchainDialog(toolchain: toolchain),
                  ),
                  icon: const Icon(Icons.build),
                  label: Text(
                    toolchain.idfPath.isEmpty ? 'ESP-IDF не найден' : 'ESP-IDF',
                  ),
                ),
              ],
            ),
            const SizedBox(height: 8),
            if (!toolchainSupported)
              Text(
                'Сборка и прошивка по USB работают на компьютере. Здесь доступна прошивка по Wi-Fi '
                'уже собранных программ.',
                style: t.textTheme.bodySmall,
              ),
            for (final dev in devs)
              Card(
                color: t.colorScheme.secondaryContainer,
                child: ListTile(
                  leading: const Icon(Icons.lightbulb),
                  title: Text(dev.$2),
                  subtitle: Text(dev.$1),
                  trailing: FilledButton(
                    onPressed: () => _importFolder(context, dev.$1),
                    child: const Text('Добавить'),
                  ),
                ),
              ),
            if (library.programs.isEmpty)
              const Padding(
                padding: EdgeInsets.all(24),
                child: Text(
                  'Программ пока нет. Добавьте проект ESP-IDF из папки или импортируйте .zip.',
                ),
              ),
            for (final p in library.programs)
              _ProgramCard(program: p, library: library, registry: registry),
          ],
        );
      },
    );
  }
}

class _ProgramCard extends StatelessWidget {
  const _ProgramCard({
    required this.program,
    required this.library,
    required this.registry,
  });

  final Program program;
  final ProgramLibrary library;
  final DeviceRegistry registry;

  String _date(DateTime d) =>
      '${d.day.toString().padLeft(2, '0')}.${d.month.toString().padLeft(2, '0')} '
      '${d.hour.toString().padLeft(2, '0')}:${d.minute.toString().padLeft(2, '0')}';

  Future<void> _build(BuildContext context) async {
    await showDialog(
      context: context,
      barrierDismissible: false,
      builder: (_) => RunDialog(
        title: 'Сборка «${program.name}»',
        job: (log, progress) => library.build(program, log),
      ),
    );
  }

  Future<void> _export(BuildContext context) async {
    final loc = await getSaveLocation(
      suggestedName: '${program.project}-${program.version}.zip',
      acceptedTypeGroups: const [
        XTypeGroup(label: 'Проект', extensions: ['zip']),
      ],
    );
    if (loc == null) return;
    try {
      await library.exportZip(program, loc.path);
      if (context.mounted) showInfo(context, 'Экспортировано: ${loc.path}');
    } catch (e) {
      if (context.mounted) showError(context, e);
    }
  }

  Future<void> _rename(BuildContext context) async {
    final name = TextEditingController(text: program.name);
    final desc = TextEditingController(text: program.description);
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Программа'),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            TextField(
              controller: name,
              decoration: const InputDecoration(labelText: 'Название'),
            ),
            TextField(
              controller: desc,
              decoration: const InputDecoration(labelText: 'Описание'),
              maxLines: 3,
            ),
          ],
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
    if (ok == true && name.text.trim().isNotEmpty) {
      await library.rename(program, name.text.trim(), desc.text.trim());
    }
  }

  Future<void> _delete(BuildContext context) async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text('Удалить «${program.name}»?'),
        content: const Text(
          'Программа и её сборка удалятся из приложения. Папка-источник не затрагивается.',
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
    if (ok == true) await library.delete(program);
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final busy = library.busy[program.id];
    final b = program.lastBuild;
    return Card(
      child: Padding(
        padding: const EdgeInsets.all(16),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                Icon(Icons.memory, color: t.colorScheme.primary),
                const SizedBox(width: 10),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(program.name, style: t.textTheme.titleMedium),
                      Text(
                        '${program.project} ${program.version} · ${program.target} · ${program.files().length} файлов',
                        style: t.textTheme.bodySmall,
                      ),
                    ],
                  ),
                ),
                PopupMenuButton<String>(
                  onSelected: (v) {
                    switch (v) {
                      case 'rename':
                        _rename(context);
                      case 'files':
                        showDialog(
                          context: context,
                          builder: (_) => _FilesDialog(program: program),
                        );
                      case 'delete':
                        _delete(context);
                    }
                  },
                  itemBuilder: (_) => const [
                    PopupMenuItem(
                      value: 'rename',
                      child: Text('Переименовать / описание'),
                    ),
                    PopupMenuItem(value: 'files', child: Text('Файлы проекта')),
                    PopupMenuItem(value: 'delete', child: Text('Удалить')),
                  ],
                ),
              ],
            ),
            if (program.description.isNotEmpty) ...[
              const SizedBox(height: 6),
              Text(program.description),
            ],
            const SizedBox(height: 8),
            if (program.origin != null) KV('Источник', program.origin!),
            KV(
              'Сборка',
              b == null
                  ? 'не собрана'
                  : b.ok
                  ? '${_date(b.at)} · ${b.version} · ${b.appSize ~/ 1024} КБ'
                  : '${_date(b.at)} · ошибка',
              color: b == null
                  ? null
                  : (b.ok ? const Color(0xFF2ECC71) : t.colorScheme.error),
            ),
            if (busy != null) ...[
              const SizedBox(height: 6),
              Text(busy),
              const LinearProgressIndicator(),
            ],
            const SizedBox(height: 10),
            Wrap(
              spacing: 8,
              runSpacing: 8,
              children: [
                FilledButton.icon(
                  onPressed: busy == null && toolchainSupported
                      ? () => _build(context)
                      : null,
                  icon: const Icon(Icons.construction),
                  label: const Text('Собрать'),
                ),
                FilledButton.tonalIcon(
                  onPressed: busy == null && program.isBuilt
                      ? () => showDialog(
                          context: context,
                          builder: (_) => _FlashDialog(
                            program: program,
                            library: library,
                            registry: registry,
                          ),
                        )
                      : null,
                  icon: const Icon(Icons.download_for_offline),
                  label: const Text('Прошить контроллер…'),
                ),
                FilledButton.tonalIcon(
                  onPressed: busy == null && program.isBuilt
                      ? () => _updateAll(context)
                      : null,
                  icon: const Icon(Icons.system_update_alt),
                  label: const Text('Обновить все платы…'),
                ),
                OutlinedButton.icon(
                  onPressed: () => _export(context),
                  icon: const Icon(Icons.ios_share),
                  label: const Text('Экспорт'),
                ),
                if (program.origin != null)
                  OutlinedButton.icon(
                    onPressed: busy == null
                        ? () async {
                            try {
                              await library.syncFromOrigin(program);
                              if (context.mounted) {
                                showInfo(
                                  context,
                                  'Исходники обновлены из папки',
                                );
                              }
                            } catch (e) {
                              if (context.mounted) showError(context, e);
                            }
                          }
                        : null,
                    icon: const Icon(Icons.sync),
                    label: const Text('Обновить из папки'),
                  ),
              ],
            ),
          ],
        ),
      ),
    );
  }
}

// ------------------------------------------------------------------ update every board

extension _UpdateAll on _ProgramCard {
  /// Every board on Wi-Fi that runs this program gets the new build (its own
  /// chip's): builds per chip first, then all uploads at once. Settings and the preset stay.
  Future<void> _updateAll(BuildContext context) async {
    final boards = [
      for (final d in registry.sorted)
        if (d.canUpdateOverWifi && d.info?.project == program.project) d,
    ];
    final others = registry.sorted
        .where(
          (d) => d.info?.project == program.project && !d.canUpdateOverWifi,
        )
        .map((d) => d.name)
        .toList();
    final picked = await showDialog<List<PumpDevice>>(
      context: context,
      builder: (_) =>
          _PickBoards(program: program, boards: boards, offline: others),
    );
    if (picked == null || picked.isEmpty || !context.mounted) return;
    await showDialog(
      context: context,
      barrierDismissible: false,
      builder: (_) => RunDialog(
        title:
            '«${program.name}» на ${picked.length} плат${picked.length == 1
                ? 'у'
                : picked.length < 5
                ? 'ы'
                : ''} по Wi-Fi',
        job: (log, progress) async {
          // 1. one build per chip type, in turn (a build already uses every core)
          final chips = {
            for (final d in picked) d.info?.chipTarget ?? program.target,
          };
          final built = <String>{};
          for (final chip in chips) {
            if (!program.isBuiltFor(chip)) {
              progress(
                FlashProgress()..stage = 'Сборка для ${chip.toUpperCase()}',
              );
              log('> сборка для ${chip.toUpperCase()}');
              if (!await library.build(program, log, target: chip)) {
                log('✗ сборка для ${chip.toUpperCase()} не удалась');
                continue;
              }
            }
            if (program.readImageFor(chip) != null) built.add(chip);
          }
          // 2. all boards at once: upload, restart, wait for each to come back
          final share = <String, double>{for (final d in picked) d.id: 0};
          void show() {
            final v =
                share.values.fold<double>(0, (a, b) => a + b) / share.length;
            progress(
              FlashProgress()
                ..stage = [
                  for (final d in picked)
                    '${d.name} ${(share[d.id]! * 100).round()}%',
                ].join(' · ')
                ..value = v,
            );
          }

          log(
            '— обновляю одновременно: ${picked.map((d) => d.name).join(', ')}',
          );
          final results = await Future.wait([
            for (final d in picked)
              () async {
                final chip = d.info?.chipTarget ?? program.target;
                final img = built.contains(chip)
                    ? program.readImageFor(chip)
                    : null;
                if (img == null) {
                  log(
                    '✗ ${d.name}: нет собранного файла для ${chip.toUpperCase()}',
                  );
                  return false;
                }
                void onChange() {
                  // upload is 0..0.9, the restart and reconnect the rest
                  share[d.id] = d.otaProgress < 1 ? d.otaProgress * 0.9 : 0.95;
                  show();
                }

                d.addListener(onChange);
                try {
                  log('✓ ${d.name}: ${await d.updateFirmware(img)}');
                  share[d.id] = 1;
                  show();
                  return true;
                } catch (e) {
                  log('✗ ${d.name}: $e');
                  share[d.id] = 1;
                  show();
                  return false;
                } finally {
                  d.removeListener(onChange);
                }
              }(),
          ]);
          final ok = results.where((r) => r).length;
          log(
            ok == picked.length
                ? 'Готово: обновлены все ($ok)'
                : 'Обновлено $ok из ${picked.length}',
          );
          return ok == picked.length;
        },
      ),
    );
  }
}

class _PickBoards extends StatefulWidget {
  const _PickBoards({
    required this.program,
    required this.boards,
    required this.offline,
  });
  final Program program;
  final List<PumpDevice> boards;
  final List<String> offline;

  @override
  State<_PickBoards> createState() => _PickBoardsState();
}

class _PickBoardsState extends State<_PickBoards> {
  late final Set<String> _on = {for (final d in widget.boards) d.id};

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return AlertDialog(
      title: Text('Обновить «${widget.program.name}»'),
      content: SizedBox(
        width: 460,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                'Каждая плата получит сборку под свой чип (S2 / S3 / C3 / C6) по Wi-Fi, все одновременно. '
                'Настройки, Wi-Fi, облако и пресет остаются.',
                style: t.textTheme.bodySmall,
              ),
              if (widget.boards.isEmpty)
                const Padding(
                  padding: EdgeInsets.only(top: 12),
                  child: Text('Нет плат с этой программой на связи по Wi-Fi.'),
                ),
              for (final d in widget.boards)
                CheckboxListTile(
                  contentPadding: EdgeInsets.zero,
                  dense: true,
                  value: _on.contains(d.id),
                  title: Text(d.name),
                  subtitle: Text(
                    '${(d.info?.chipTarget ?? '?').toUpperCase()} · сейчас ${d.info?.fw ?? '?'} (сборка ${d.info?.buildStamp ?? '?'})',
                  ),
                  onChanged: (v) => setState(
                    () => v == true ? _on.add(d.id) : _on.remove(d.id),
                  ),
                ),
              if (widget.offline.isNotEmpty)
                Padding(
                  padding: const EdgeInsets.only(top: 8),
                  child: Text(
                    'Не на связи по Wi-Fi (обновить позже или по USB): ${widget.offline.join(', ')}',
                    style: t.textTheme.bodySmall,
                  ),
                ),
            ],
          ),
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: _on.isEmpty
              ? null
              : () => Navigator.pop(context, [
                  for (final d in widget.boards)
                    if (_on.contains(d.id)) d,
                ]),
          child: Text('Обновить (${_on.length})'),
        ),
      ],
    );
  }
}

// ------------------------------------------------------------------ choose a target and flash

class _FlashDialog extends StatefulWidget {
  const _FlashDialog({
    required this.program,
    required this.library,
    required this.registry,
  });

  final Program program;
  final ProgramLibrary library;
  final DeviceRegistry registry;

  @override
  State<_FlashDialog> createState() => _FlashDialogState();
}

class _FlashDialogState extends State<_FlashDialog> {
  List<SerialPortInfo> _ports = [];
  Timer? _timer;
  String? _target; // "usb:<path>" or "wifi:<device id>"
  bool _erase = false;

  @override
  void initState() {
    super.initState();
    _scan();
    _timer = Timer.periodic(const Duration(milliseconds: 1500), (_) => _scan());
  }

  @override
  void dispose() {
    _timer?.cancel();
    super.dispose();
  }

  Future<void> _scan() async {
    if (!serialSupported) return;
    final ports = (await listSerialPortsAsync())
        .where((p) => p.isEspressif)
        .toList();
    if (mounted) setState(() => _ports = ports);
  }

  PumpDevice? _deviceOnPort(String path) => widget.registry.devices.values
      .where((d) => d.usb?.path == path)
      .firstOrNull;

  String _portLabel(SerialPortInfo p) {
    if (p.isBootloader) return 'Плата в режиме прошивки (новая или пустая)';
    final d = _deviceOnPort(p.path);
    if (d != null) {
      return '${d.name} (${d.info?.project ?? ''} ${d.info?.fw ?? ''})';
    }
    return '${p.product ?? 'ESP32'}: другая прошивка';
  }

  Future<void> _go() async {
    final t = _target!;
    final img = widget.program.readImage();
    if (img == null) return;
    Navigator.pop(context);
    final nav = Navigator.of(context, rootNavigator: true);
    if (t.startsWith('usb:')) {
      final path = t.substring(4);
      final flasher = UsbFlasher(widget.library.toolchain, widget.registry);
      await showDialog(
        context: nav.context,
        barrierDismissible: false,
        builder: (_) => RunDialog(
          title: 'Прошивка «${widget.program.name}» по USB',
          job: (log, progress) => flasher.flash(
            program: widget.program,
            portPath: path,
            erase: _erase,
            onLine: log,
            onProgress: progress,
            ensureBuilt: (chip) =>
                widget.library.build(widget.program, log, target: chip),
          ),
        ),
      );
    } else {
      final d = widget.registry.devices[t.substring(5)];
      if (d == null) return;
      final other =
          d.info != null &&
          d.info!.project.isNotEmpty &&
          d.info!.project != img.project;
      if (other) {
        final ok = await showDialog<bool>(
          context: nav.context,
          builder: (ctx) => AlertDialog(
            title: const Text('Другая программа'),
            content: Text(
              'На «${d.name}» сейчас «${d.info!.project}», а вы ставите «${img.project}». '
              'Если новая программа не умеет работать с приложением (Wi-Fi + API), '
              'вернуть контроллер можно будет только по USB.',
            ),
            actions: [
              TextButton(
                onPressed: () => Navigator.pop(ctx, false),
                child: const Text('Отмена'),
              ),
              FilledButton(
                onPressed: () => Navigator.pop(ctx, true),
                child: const Text('Поставить'),
              ),
            ],
          ),
        );
        if (ok != true) return;
      }
      if (!nav.mounted) return;
      await showDialog(
        context: nav.context,
        barrierDismissible: false,
        builder: (_) => RunDialog(
          title: 'Прошивка «${widget.program.name}» по Wi-Fi на «${d.name}»',
          job: (log, progress) async {
            // the image must be for the controller's chip (S2 / S3 / C3 / C6)
            final chip = d.info?.chipTarget ?? widget.program.target;
            if (!widget.program.isBuiltFor(chip)) {
              progress(
                FlashProgress()..stage = 'Сборка для ${chip.toUpperCase()}',
              );
              if (!await widget.library.build(
                widget.program,
                log,
                target: chip,
              )) {
                return false;
              }
            }
            final img = widget.program.readImageFor(chip);
            if (img == null) {
              log('✗ нет собранного файла для $chip');
              return false;
            }
            log(
              'Файл: ${img.fileName}, ${img.project} ${img.version} (сборка ${img.buildStamp}, $chip)',
            );
            final sub = d.addListener;
            void onChange() => progress(
              FlashProgress()
                ..stage = d.otaStage ?? 'Готово'
                ..value = d.otaProgress < 1 ? d.otaProgress : null,
            );
            sub(onChange);
            try {
              final msg = await d.updateFirmware(img, allowOther: other);
              log('✓ $msg');
              return true;
            } catch (e) {
              log('✗ $e');
              return false;
            } finally {
              d.removeListener(onChange);
            }
          },
        ),
      );
    }
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final wifi = widget.registry.devices.values
        .where((d) => d.canUpdateOverWifi)
        .toList();
    final img = widget.program.readImage();
    return AlertDialog(
      title: Text('Прошить «${widget.program.name}»'),
      content: SizedBox(
        width: 480,
        child: SingleChildScrollView(
          child: RadioGroup<String>(
            groupValue: _target,
            onChanged: (v) => setState(() => _target = v),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                if (img != null)
                  Text(
                    '${img.project} ${img.version} · сборка ${img.buildStamp} · ${img.size ~/ 1024} КБ',
                    style: t.textTheme.bodySmall,
                  ),
                const SizedBox(height: 12),
                Text(
                  'По USB (любая плата, в том числе новая)',
                  style: t.textTheme.titleSmall,
                ),
                if (!serialSupported || !toolchainSupported)
                  const Text('Недоступно на этом устройстве.')
                else if (_ports.isEmpty)
                  const Padding(
                    padding: EdgeInsets.all(8),
                    child: Text('Подключите плату кабелем…'),
                  )
                else
                  for (final p in _ports)
                    RadioListTile<String>(
                      dense: true,
                      value: 'usb:${p.path}',
                      title: Text(_portLabel(p)),
                      subtitle: Text(p.path),
                    ),
                if (_target?.startsWith('usb:') == true)
                  CheckboxListTile(
                    dense: true,
                    value: _erase,
                    onChanged: (v) => setState(() => _erase = v ?? false),
                    title: const Text('Стереть всю память перед записью'),
                    subtitle: const Text(
                      'для новой платы или после чужой прошивки; настройки и Wi-Fi удалятся',
                    ),
                  ),
                const SizedBox(height: 12),
                Text(
                  'По Wi-Fi (контроллеры с нашей прошивкой)',
                  style: t.textTheme.titleSmall,
                ),
                if (wifi.isEmpty)
                  const Padding(
                    padding: EdgeInsets.all(8),
                    child: Text('Нет контроллеров на связи по Wi-Fi'),
                  )
                else
                  for (final d in wifi)
                    RadioListTile<String>(
                      dense: true,
                      value: 'wifi:${d.id}',
                      title: Text(d.name),
                      subtitle: Text(
                        '${d.wifi!.address} · сейчас ${d.info?.project ?? '?'} ${d.info?.fw ?? ''}',
                      ),
                    ),
              ],
            ),
          ),
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: _target == null ? null : _go,
          child: const Text('Прошить'),
        ),
      ],
    );
  }
}

// ------------------------------------------------------------------ running job with a live log

/// Dialog that runs a long job (build, flash) and shows its live log.
class RunDialog extends StatefulWidget {
  const RunDialog({super.key, required this.title, required this.job});

  final String title;
  final Future<bool> Function(
    void Function(String) log,
    void Function(FlashProgress) progress,
  )
  job;

  @override
  State<RunDialog> createState() => RunDialogState();
}

class RunDialogState extends State<RunDialog> {
  final _lines = <String>[];
  final _scroll = ScrollController();
  FlashProgress? _progress;
  bool? _ok;

  @override
  void initState() {
    super.initState();
    // Start after the first frame: the job notifies listeners (busy state, log)
    // right away, which is not allowed while the dialog is being built.
    WidgetsBinding.instance.addPostFrameCallback((_) => _start());
  }

  void _start() {
    widget
        .job(_log, (p) {
          if (mounted) setState(() => _progress = p);
        })
        .then(
          (ok) {
            if (mounted) setState(() => _ok = ok);
          },
          onError: (Object e) {
            _log('✗ $e');
            if (mounted) setState(() => _ok = false);
          },
        );
  }

  void _log(String l) {
    if (!mounted) return;
    setState(() {
      _lines.add(l);
      if (_lines.length > 3000) _lines.removeRange(0, 500);
    });
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (_scroll.hasClients) _scroll.jumpTo(_scroll.position.maxScrollExtent);
    });
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final running = _ok == null;
    return AlertDialog(
      title: Row(
        children: [
          Expanded(child: Text(widget.title)),
          if (!running)
            Icon(
              _ok! ? Icons.check_circle : Icons.error,
              color: _ok! ? const Color(0xFF2ECC71) : t.colorScheme.error,
            ),
        ],
      ),
      content: SizedBox(
        width: 720,
        height: 440,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (running) ...[
              if (_progress?.needButtons == true)
                Card(
                  color: t.colorScheme.tertiaryContainer,
                  child: const Padding(
                    padding: EdgeInsets.all(12),
                    child: Text(
                      'Зажмите кнопку 0 (BOOT) на плате, нажмите и отпустите RST, затем отпустите 0.',
                    ),
                  ),
                ),
              Text(_progress?.stage ?? 'Выполняется…'),
              const SizedBox(height: 4),
              LinearProgressIndicator(value: _progress?.value),
              const SizedBox(height: 8),
            ],
            Expanded(
              child: Container(
                decoration: BoxDecoration(
                  color: Colors.black,
                  borderRadius: BorderRadius.circular(8),
                ),
                padding: const EdgeInsets.all(8),
                child: ListView.builder(
                  controller: _scroll,
                  itemCount: _lines.length,
                  itemBuilder: (_, i) => Text(
                    _lines[i],
                    style: TextStyle(
                      fontFamily: 'Menlo',
                      fontSize: 11,
                      color:
                          _lines[i].startsWith('✗') ||
                              _lines[i].contains('error:')
                          ? const Color(0xFFFF6B6B)
                          : _lines[i].startsWith('✓')
                          ? const Color(0xFF2ECC71)
                          : const Color(0xFFCCCCCC),
                    ),
                  ),
                ),
              ),
            ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: () =>
              Clipboard.setData(ClipboardData(text: _lines.join('\n'))),
          child: const Text('Копировать лог'),
        ),
        FilledButton(
          onPressed: running ? null : () => Navigator.pop(context),
          child: const Text('Закрыть'),
        ),
      ],
    );
  }
}

// ------------------------------------------------------------------ files and ESP-IDF settings

class _FilesDialog extends StatelessWidget {
  const _FilesDialog({required this.program});

  final Program program;

  @override
  Widget build(BuildContext context) {
    final files = program.files();
    return AlertDialog(
      title: Text('Файлы «${program.name}»'),
      content: SizedBox(
        width: 520,
        height: 420,
        child: ListView(
          children: [
            for (final f in files)
              ListTile(
                dense: true,
                leading: const Icon(Icons.description, size: 18),
                title: Text(f),
                onTap: () => showDialog(
                  context: context,
                  builder: (_) => AlertDialog(
                    title: Text(f),
                    content: SizedBox(
                      width: 760,
                      height: 520,
                      child: SingleChildScrollView(
                        child: SelectableText(
                          _read('${program.src.path}/$f'),
                          style: const TextStyle(
                            fontFamily: 'Menlo',
                            fontSize: 12,
                          ),
                        ),
                      ),
                    ),
                    actions: [
                      TextButton(
                        onPressed: () => Navigator.pop(context),
                        child: const Text('Закрыть'),
                      ),
                    ],
                  ),
                ),
              ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Закрыть'),
        ),
      ],
    );
  }

  static String _read(String path) {
    try {
      return File(path).readAsStringSync();
    } catch (_) {
      return '(двоичный файл)';
    }
  }
}

class _ToolchainDialog extends StatefulWidget {
  const _ToolchainDialog({required this.toolchain});

  final Toolchain toolchain;

  @override
  State<_ToolchainDialog> createState() => _ToolchainDialogState();
}

class _ToolchainDialogState extends State<_ToolchainDialog> {
  late final _idf = TextEditingController(text: widget.toolchain.idfPath);
  late final _extra = TextEditingController(text: widget.toolchain.extraPath);
  bool _checking = false;
  String? _findNote;

  @override
  void initState() {
    super.initState();
    // nothing set: look for ESP-IDF at once and check what was found
    if (_idf.text.trim().isEmpty) _find(checkAfter: true);
  }

  void _find({bool checkAfter = false}) {
    final found = widget.toolchain.detect();
    setState(() {
      if (found == null) {
        _findNote = 'ESP-IDF не найден на этом компьютере';
      } else {
        _idf.text = found;
        _findNote = 'найден: $found';
      }
    });
    if (found != null && checkAfter) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) _check();
      });
    }
  }

  Future<void> _check() async {
    final tc = widget.toolchain
      ..idfPath = _idf.text.trim()
      ..extraPath = _extra.text.trim();
    await tc.save();
    setState(() => _checking = true);
    await tc.check();
    if (mounted) setState(() => _checking = false);
  }

  @override
  Widget build(BuildContext context) {
    final tc = widget.toolchain;
    final t = Theme.of(context);
    return AlertDialog(
      title: const Text('ESP-IDF для сборки'),
      content: SizedBox(
        width: 520,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            TextField(
              controller: _idf,
              decoration: InputDecoration(
                labelText: 'Папка ESP-IDF',
                helperText: _findNote,
                suffixIcon: IconButton(
                  tooltip: 'Найти ESP-IDF на компьютере',
                  icon: const Icon(Icons.search),
                  onPressed: _checking ? null : () => _find(checkAfter: true),
                ),
              ),
            ),
            if (!Platform.isWindows)
              TextField(
                controller: _extra,
                decoration: const InputDecoration(
                  labelText: 'Дополнительный PATH',
                  helperText: 'Python 3.12, Homebrew (определяется сам)',
                ),
              ),
            const SizedBox(height: 12),
            if (_checking)
              const LinearProgressIndicator()
            else if (tc.version != null)
              Text(
                '✓ ${tc.version}',
                style: const TextStyle(color: Color(0xFF2ECC71)),
              )
            else if (tc.checkError != null)
              Text(
                '✗ ${tc.checkError}',
                style: TextStyle(color: t.colorScheme.error),
              ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: _checking ? null : _check,
          child: const Text('Сохранить и проверить'),
        ),
        FilledButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Закрыть'),
        ),
      ],
    );
  }
}

// ------------------------------------------------------------------ new board: pick a program and flash

/// Flashes a program from the library onto the board on [port] (blank, erased or
/// with other firmware). Builds the program first if needed.
Future<void> flashProgramToPort(
  BuildContext context,
  ProgramLibrary library,
  DeviceRegistry registry,
  SerialPortInfo port, {
  bool erase = false,
}) async {
  if (!toolchainSupported) {
    showError(context, 'Прошивка по USB доступна только на компьютере');
    return;
  }
  if (library.programs.isEmpty) {
    await showDialog(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('В библиотеке нет программ'),
        content: const Text(
          'Откройте вкладку «Программы» и добавьте проект: «Импорт .zip» или «Добавить из папки». '
          'Потом вернитесь сюда и нажмите «Прошить программу…».',
        ),
        actions: [
          FilledButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Понятно'),
          ),
        ],
      ),
    );
    return;
  }
  final choice = await showDialog<(Program, bool)>(
    context: context,
    builder: (_) =>
        _PickProgramDialog(library: library, port: port, erase: erase),
  );
  if (choice == null || !context.mounted) return;
  final (program, eraseAll) = choice;
  final flasher = UsbFlasher(library.toolchain, registry);
  await showDialog(
    context: context,
    barrierDismissible: false,
    builder: (_) => RunDialog(
      title: 'Новая плата: «${program.name}»',
      // the chip is asked first; the program is built for it if needed
      job: (log, progress) => flasher.flash(
        program: program,
        portPath: port.path,
        erase: eraseAll,
        onLine: log,
        onProgress: progress,
        ensureBuilt: (chip) => library.build(program, log, target: chip),
      ),
    ),
  );
}

class _PickProgramDialog extends StatefulWidget {
  const _PickProgramDialog({
    required this.library,
    required this.port,
    this.erase = false,
  });

  final ProgramLibrary library;
  final SerialPortInfo port;
  final bool erase;

  @override
  State<_PickProgramDialog> createState() => _PickProgramDialogState();
}

class _PickProgramDialogState extends State<_PickProgramDialog> {
  Program? _program;
  late bool _erase = widget.erase;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return AlertDialog(
      title: Text(
        widget.erase
            ? 'Стереть и записать программу'
            : 'Какую программу записать?',
      ),
      content: SizedBox(
        width: 480,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text('Плата: ${widget.port.path}', style: t.textTheme.bodySmall),
              const SizedBox(height: 8),
              RadioGroup<Program>(
                groupValue: _program,
                onChanged: (v) => setState(() => _program = v),
                child: Column(
                  children: [
                    for (final p in widget.library.programs)
                      RadioListTile<Program>(
                        dense: true,
                        value: p,
                        title: Text(p.name),
                        subtitle: Text(
                          '${p.project} ${p.version} · ${p.isBuilt ? 'собрана' : 'не собрана: соберётся перед записью'}',
                        ),
                      ),
                  ],
                ),
              ),
              CheckboxListTile(
                dense: true,
                value: _erase,
                onChanged: (v) => setState(() => _erase = v ?? false),
                title: const Text('Стереть всю память перед записью'),
                subtitle: const Text(
                  'нужно после чужой прошивки; на только что стёртой плате не обязательно',
                ),
              ),
            ],
          ),
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: _program == null
              ? null
              : () => Navigator.pop(context, (_program!, _erase)),
          child: const Text('Записать'),
        ),
      ],
    );
  }
}

// ------------------------------------------------------------------ erase a board

/// Erases the whole flash of the board on [portPath] after a confirmation.
Future<void> eraseBoard(
  BuildContext context,
  ProgramLibrary library,
  DeviceRegistry registry,
  String portPath, {
  String? name,
}) async {
  if (!toolchainSupported) {
    showError(context, 'Стирание по USB доступно только на компьютере');
    return;
  }
  final ok = await showDialog<bool>(
    context: context,
    builder: (ctx) => AlertDialog(
      title: Text('Стереть ${name != null ? '«$name»' : 'плату'}?'),
      content: const Text(
        'Будет стёрта вся память контроллера: программа, настройки насоса и экрана, сохранённые сети Wi-Fi, имя.\n\n'
        'Насос отключится (GPIO15 = 0): без программы ULP не работает.\n\n'
        'После стирания плата останется в режиме прошивки и появится как «Новая плата».',
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(ctx, false),
          child: const Text('Отмена'),
        ),
        FilledButton(
          style: FilledButton.styleFrom(
            backgroundColor: Theme.of(ctx).colorScheme.error,
          ),
          onPressed: () => Navigator.pop(ctx, true),
          child: const Text('Стереть всё'),
        ),
      ],
    ),
  );
  if (ok != true || !context.mounted) return;
  final flasher = UsbFlasher(library.toolchain, registry);
  await showDialog(
    context: context,
    barrierDismissible: false,
    builder: (_) => RunDialog(
      title: 'Стирание ${name ?? portPath}',
      job: (log, progress) =>
          flasher.erase(portPath: portPath, onLine: log, onProgress: progress),
    ),
  );
}

// ------------------------------------------------------------------ back up a board

/// Saves the whole flash of [device] (program with all its settings, Wi-Fi,
/// name) to a .bin file the user picks. The running program hands it over
/// (command flash_read, over Wi-Fi or USB, the program keeps working); a
/// program without that command is read over USB in ROM download mode.
Future<void> backupBoard(
  BuildContext context,
  ProgramLibrary library,
  DeviceRegistry registry,
  PumpDevice device,
) async {
  final name = device.name;
  final now = DateTime.now();
  String two(int v) => v.toString().padLeft(2, '0');
  final stamp =
      '${now.year}-${two(now.month)}-${two(now.day)}_${two(now.hour)}-${two(now.minute)}';
  final base = (name.isEmpty ? device.id : name)
      .replaceAll(RegExp(r'[\\/:*?"<>|]'), '_')
      .trim();
  final loc = await getSaveLocation(
    suggestedName: '${base}_$stamp.bin',
    confirmButtonText: 'Сохранить',
    acceptedTypeGroups: const [
      XTypeGroup(label: 'Образ памяти', extensions: ['bin']),
    ],
  );
  if (loc == null || !context.mounted) return;
  final path = loc.path.toLowerCase().endsWith('.bin')
      ? loc.path
      : '${loc.path}.bin';
  await showDialog(
    context: context,
    barrierDismissible: false,
    builder: (_) => RunDialog(
      title: 'Сохранение прошивки $name',
      job: (log, progress) async {
        final r = await readFlashFromProgram(device, path, log, progress);
        if (r != null) return r;
        // the program does not know flash_read: ROM download mode over USB
        final usb = device.usb?.path;
        if (usb == null || !toolchainSupported) {
          log(
            '✗ Прошивка контроллера старая и не умеет отдавать память. Обновите её '
            '(«Записать программу по Wi-Fi…») или подключите плату по USB.',
          );
          return false;
        }
        log(
          'Прошивка старая: читаю по USB в режиме прошивки. Программа на это время '
          'остановится; у ESP32-S2 чтение может зависать — тогда окно попросит нажать RST.',
        );
        return UsbFlasher(library.toolchain, registry).backup(
          portPath: usb,
          outPath: path,
          onLine: log,
          onProgress: progress,
        );
      },
    ),
  );
}

/// Reads the whole flash through the running program, 4 KB per flash_read,
/// each piece checked by its CRC-32 and asked again on a failure.
/// null = the program has no flash_read (older firmware).
Future<bool?> readFlashFromProgram(
  PumpDevice device,
  String outPath,
  void Function(String) log,
  void Function(FlashProgress) progress,
) async {
  const piece = 4096;
  ControllerLink? direct() {
    final l = device.link;
    return l == null || l.kind == LinkKind.cloud ? null : l;
  }

  Future<Map> ask(int off) async {
    final l = direct();
    if (l == null) {
      throw LinkException('нет связи по Wi-Fi или USB (через облако не читаю)');
    }
    final d = await l.request(
      'flash_read',
      args: {'off': off, 'len': piece},
      timeout: const Duration(seconds: 6),
    );
    if (d is! Map) throw const FormatException('ответ не тот');
    final bytes = base64.decode('${d['b64']}');
    if (bytes.length != d['len'] || getCrc32(bytes) != d['crc']) {
      throw const FormatException('контрольная сумма не сошлась');
    }
    return {...d, 'bytes': bytes};
  }

  // first piece: does the program know the command, how big is the flash
  Map first;
  try {
    first = await ask(0);
  } on ApiException catch (e) {
    if ('$e'.contains('unknown command')) return null;
    log('✗ $e');
    return false;
  } catch (e) {
    log('✗ $e');
    return false;
  }
  final size = (first['size'] as num).toInt();
  log(
    'Читаю ${size ~/ 1024} КБ через программу контроллера '
    '(${direct()?.kind.label ?? ''}); она продолжает работать.',
  );
  final tmp = File('$outPath.part');
  final f = await tmp.open(mode: FileMode.write);
  final sw = Stopwatch()..start();
  try {
    await f.writeFrom(first['bytes'] as List<int>);
    var lastTen = 0;
    for (var off = piece; off < size; off += piece) {
      Map? d;
      for (var attempt = 1; d == null; attempt++) {
        try {
          d = await ask(off);
        } catch (e) {
          if (attempt >= 5) {
            log('✗ ${off ~/ 1024} КБ: $e');
            return false;
          }
          log('  повтор ${off ~/ 1024} КБ: $e');
          await Future.delayed(Duration(milliseconds: 500 * attempt));
        }
      }
      await f.writeFrom(d['bytes'] as List<int>);
      final done = off + piece;
      progress(
        FlashProgress()
          ..stage = 'Чтение памяти'
          ..value = done / size,
      );
      if (done * 10 ~/ size > lastTen) {
        lastTen = done * 10 ~/ size;
        log('  ${lastTen * 10} %');
      }
    }
    await f.close();
    final out = File(outPath);
    if (out.existsSync()) out.deleteSync();
    await tmp.rename(outPath);
    log(
      '✓ Сохранено ${size ~/ 1024} КБ за ${sw.elapsed.inSeconds} с: $outPath',
    );
    log('Вернуть: кнопка «Восстановить из файла (USB)…».');
    return true;
  } finally {
    try {
      await f.close();
    } catch (_) {}
    if (tmp.existsSync()) {
      try {
        tmp.deleteSync();
      } catch (_) {}
    }
  }
}

/// Writes a .bin saved by [backupBoard] back onto the board on [portPath]
/// after the user picks the file and confirms.
Future<void> restoreBoard(
  BuildContext context,
  ProgramLibrary library,
  DeviceRegistry registry,
  String portPath, {
  String? name,
}) async {
  if (!toolchainSupported) {
    showError(context, 'Восстановление по USB доступно только на компьютере');
    return;
  }
  final f = await openFile(
    confirmButtonText: 'Выбрать',
    acceptedTypeGroups: const [
      XTypeGroup(label: 'Образ памяти', extensions: ['bin']),
    ],
  );
  if (f == null || !context.mounted) return;
  final file = File(f.path);
  final chip = UsbFlasher.imageChip(file);
  if (chip == null) {
    showError(
      context,
      'Это не образ памяти: нужен файл, сохранённый кнопкой «Сохранить прошивку с настройками»',
    );
    return;
  }
  final ok = await showDialog<bool>(
    context: context,
    builder: (ctx) => AlertDialog(
      title: Text(
        'Восстановить ${name != null ? '«$name»' : 'плату'} из файла?',
      ),
      content: Text(
        'Файл: ${f.name}\n'
        'Чип: ${chip.toUpperCase()}, ${file.lengthSync() ~/ 1024} КБ\n\n'
        'Вся память контроллера будет заменена содержимым файла: программа, настройки, '
        'сети Wi-Fi и имя станут такими, как в момент сохранения. Текущие настройки пропадут.\n\n'
        'На время записи (до пары минут) программа на плате остановится.',
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(ctx, false),
          child: const Text('Отмена'),
        ),
        FilledButton(
          style: FilledButton.styleFrom(
            backgroundColor: Theme.of(ctx).colorScheme.error,
          ),
          onPressed: () => Navigator.pop(ctx, true),
          child: const Text('Восстановить'),
        ),
      ],
    ),
  );
  if (ok != true || !context.mounted) return;
  final flasher = UsbFlasher(library.toolchain, registry);
  await showDialog(
    context: context,
    barrierDismissible: false,
    builder: (_) => RunDialog(
      title: 'Восстановление ${name ?? portPath}',
      job: (log, progress) => flasher.restore(
        portPath: portPath,
        inPath: file.path,
        onLine: log,
        onProgress: progress,
      ),
    ),
  );
}

// ------------------------------------------------------------------ from the controller page, over Wi-Fi

/// Picks a program from the library and installs it on [device] over Wi-Fi
/// (builds it first if needed). Works without a cable.
Future<void> flashProgramOverWifi(
  BuildContext context,
  ProgramLibrary library,
  PumpDevice device,
) async {
  if (library.programs.isEmpty) {
    showError(
      context,
      'В библиотеке нет программ: добавьте проект на вкладке «Программы»',
    );
    return;
  }
  final program = await showDialog<Program>(
    context: context,
    builder: (ctx) => SimpleDialog(
      title: Text('Записать программу на «${device.name}» по Wi-Fi'),
      children: [
        for (final p in library.programs)
          SimpleDialogOption(
            onPressed: () => Navigator.pop(ctx, p),
            child: ListTile(
              contentPadding: EdgeInsets.zero,
              leading: const Icon(Icons.memory),
              title: Text(p.name),
              subtitle: Text(
                '${p.project} ${p.version} · ${p.isBuilt ? 'собрана' : (toolchainSupported ? 'соберётся перед записью' : 'не собрана')}'
                '${p.project == device.info?.project ? ' · та же программа' : ''}',
              ),
            ),
          ),
      ],
    ),
  );
  if (program == null || !context.mounted) return;
  if (!program.isBuilt && !toolchainSupported) {
    showError(
      context,
      'Программа не собрана, а собрать её можно только на компьютере',
    );
    return;
  }
  final other =
      (device.info?.project ?? '').isNotEmpty &&
      device.info!.project != program.project;
  if (other) {
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Другая программа'),
        content: Text(
          'Сейчас на «${device.name}» — ${device.info!.project}, будет — ${program.project}.\n\n'
          'Настройки программ хранятся раздельно; Wi-Fi и имя останутся. Если новая программа не умеет '
          'работать с приложением, вернуть контроллер можно будет только по USB.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Записать'),
          ),
        ],
      ),
    );
    if (ok != true || !context.mounted) return;
  }
  await showDialog(
    context: context,
    barrierDismissible: false,
    builder: (_) => RunDialog(
      title: '«${program.name}» на «${device.name}» по Wi-Fi',
      job: (log, progress) async {
        final chip = device.info?.chipTarget ?? program.target;
        if (!program.isBuiltFor(chip)) {
          progress(FlashProgress()..stage = 'Сборка для ${chip.toUpperCase()}');
          if (!await library.build(program, log, target: chip)) return false;
        }
        final img = program.readImageFor(chip);
        if (img == null) {
          log('✗ нет собранного файла');
          return false;
        }
        log(
          'Файл: ${img.project} ${img.version} (сборка ${img.buildStamp}, ${img.size ~/ 1024} КБ)',
        );
        void onChange() => progress(
          FlashProgress()
            ..stage = device.otaStage ?? 'Готово'
            ..value = device.otaProgress < 1 ? device.otaProgress : null,
        );
        device.addListener(onChange);
        try {
          log('✓ ${await device.updateFirmware(img, allowOther: other)}');
          return true;
        } catch (e) {
          log('✗ $e');
          return false;
        } finally {
          device.removeListener(onChange);
        }
      },
    ),
  );
}

/// Erases all settings of the program on [device] (any link: Wi-Fi or USB) and reboots it.
Future<void> factoryResetDevice(BuildContext context, PumpDevice device) async {
  var keepWifi = true;
  final ok = await showDialog<bool>(
    context: context,
    builder: (ctx) => StatefulBuilder(
      builder: (ctx, setState) => AlertDialog(
        title: Text('Сбросить настройки «${device.name}»?'),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(
              device.isZap
                  ? 'Будут стёрты каналы, расписания, настройки напряжения и инвертора, экрана и имя. '
                        'Все выходы выключатся. Программа останется.'
                  : 'Будут стёрты условия работы насоса, настройки экрана и имя. Программа останется, '
                        'насос продолжит работать с настройками по умолчанию.',
            ),
            const SizedBox(height: 8),
            CheckboxListTile(
              contentPadding: EdgeInsets.zero,
              value: keepWifi,
              onChanged: (v) => setState(() => keepWifi = v ?? true),
              title: const Text('Оставить сохранённые сети Wi-Fi'),
              subtitle: Text(
                keepWifi ? 'контроллер вернётся в сеть сам' : 'контроллер поднимет свою точку доступа TOR-…; связь по Wi-Fi пропадёт',
              ),
            ),
            const Text(
              'Полностью стереть память вместе с программой можно только по USB.',
            ),
          ],
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('Отмена'),
          ),
          FilledButton(
            style: FilledButton.styleFrom(
              backgroundColor: Theme.of(ctx).colorScheme.error,
            ),
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Сбросить'),
          ),
        ],
      ),
    ),
  );
  if (ok != true || !context.mounted) return;
  try {
    await device.command('factory_reset', args: {'keep_wifi': keepWifi});
    device.display = null;
    device.config = null;
    device.zapConfig = null;
    if (context.mounted) {
      showInfo(context, 'Настройки сброшены, контроллер перезагружается');
    }
  } catch (e) {
    if (context.mounted) showError(context, e);
  }
}
