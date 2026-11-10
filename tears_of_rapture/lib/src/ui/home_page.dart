import 'package:flutter/material.dart';

import '../device.dart';
import '../link/serial_link.dart';
import '../models.dart';
import '../registry.dart';
import '../programs/library.dart';
import 'cloud_dialog.dart';
import 'device_page.dart';
import 'presets_page.dart';
import 'programs_page.dart';
import 'widgets.dart';

class HomePage extends StatefulWidget {
  const HomePage({super.key, required this.registry, required this.library});

  final DeviceRegistry registry;
  final ProgramLibrary library;

  @override
  State<HomePage> createState() => _HomePageState();
}

class _HomePageState extends State<HomePage> {
  String? _selectedId;

  DeviceRegistry get reg => widget.registry;

  Future<void> _addByAddress() async {
    final ctrl = TextEditingController();
    final host = await showDialog<String>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Добавить по адресу'),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            TextField(
              controller: ctrl,
              autofocus: true,
              decoration: const InputDecoration(
                labelText: 'IP или имя',
                hintText: '192.168.1.50 или tor-4b59a2.local',
              ),
              onSubmitted: (v) => Navigator.pop(ctx, v),
            ),
            const SizedBox(height: 12),
            Text(
              'Если контроллер раздаёт свою сеть TOR-xxxxxx (Wi-Fi не настроен), '
              'подключитесь к ней (пароль tears1234) и введите 192.168.4.1',
              style: Theme.of(ctx).textTheme.bodySmall,
            ),
          ],
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, ctrl.text),
            child: const Text('Добавить'),
          ),
        ],
      ),
    );
    if (host == null || host.trim().isEmpty || !mounted) return;
    final messenger = ScaffoldMessenger.of(context);
    messenger.showSnackBar(SnackBar(content: Text('Подключаюсь к $host…')));
    final ok = await reg.addManualHost(host);
    messenger.hideCurrentSnackBar();
    messenger.showSnackBar(
      SnackBar(
        content: Text(
          ok ? 'Контроллер добавлен' : 'По адресу $host контроллер не ответил',
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: reg,
      builder: (context, _) {
        final devices = reg.sorted;
        return LayoutBuilder(
          builder: (context, box) {
            final wide = box.maxWidth >= 900;
            final selected =
                devices.where((d) => d.id == _selectedId).firstOrNull ??
                (wide ? devices.firstOrNull : null);

            final list = _DeviceList(
              registry: reg,
              library: widget.library,
              devices: devices,
              selectedId: wide ? selected?.id : null,
              onTap: (d) {
                if (wide) {
                  setState(() => _selectedId = d.id);
                } else {
                  Navigator.push(
                    context,
                    MaterialPageRoute(builder: (_) => DevicePage(device: d)),
                  );
                }
              },
            );

            final controllers = wide
                ? Row(
                    children: [
                      SizedBox(width: 340, child: list),
                      const VerticalDivider(width: 1),
                      Expanded(
                        child: selected == null
                            ? const Center(child: Text('Выберите контроллер'))
                            : DeviceView(
                                key: ValueKey(selected.id),
                                device: selected,
                              ),
                      ),
                    ],
                  )
                : list;
            return DefaultTabController(
              length: 3,
              child: Scaffold(
                appBar: AppBar(
                  title: const Text('Tears Of Rapture'),
                  bottom: const TabBar(
                    tabs: [
                      Tab(
                        icon: Icon(Icons.developer_board),
                        text: 'Контроллеры',
                      ),
                      Tab(icon: Icon(Icons.bookmarks), text: 'Пресеты'),
                      Tab(icon: Icon(Icons.memory), text: 'Программы'),
                    ],
                  ),
                  actions: [
                    CloudButton(registry: reg),
                    IconButton(
                      tooltip: 'Добавить по адресу',
                      icon: const Icon(Icons.add_link),
                      onPressed: _addByAddress,
                    ),
                    const SizedBox(width: 8),
                  ],
                ),
                body: TabBarView(
                  physics: const NeverScrollableScrollPhysics(),
                  children: [
                    controllers,
                    PresetsView(registry: reg),
                    ProgramsView(library: widget.library, registry: reg),
                  ],
                ),
              ),
            );
          },
        );
      },
    );
  }
}

class _DeviceList extends StatelessWidget {
  const _DeviceList({
    required this.registry,
    required this.library,
    required this.devices,
    required this.selectedId,
    required this.onTap,
  });

  final DeviceRegistry registry;
  final ProgramLibrary library;
  final List<PumpDevice> devices;
  final String? selectedId;
  final void Function(PumpDevice) onTap;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return ListView(
      padding: const EdgeInsets.all(12),
      children: [
        for (final d in devices)
          _DeviceTile(
            device: d,
            selected: d.id == selectedId,
            onTap: () => onTap(d),
            onForget: () => registry.forget(d.id),
          ),
        for (final p in registry.newBoards)
          Card(
            color: t.colorScheme.tertiaryContainer,
            child: Padding(
              padding: const EdgeInsets.all(14),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      Icon(
                        Icons.memory,
                        size: 32,
                        color: t.colorScheme.onTertiaryContainer,
                      ),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text('Новая плата', style: t.textTheme.titleMedium),
                            Text(
                              p.isBootloader
                                  ? 'пустая или в режиме прошивки · ${p.path}'
                                  : 'другая прошивка (${p.product ?? 'ESP32'}) · ${p.path}',
                              style: t.textTheme.bodySmall,
                            ),
                          ],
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
                        onPressed: () =>
                            flashProgramToPort(context, library, registry, p),
                        icon: const Icon(Icons.download_for_offline),
                        label: const Text('Прошить программу…'),
                      ),
                      OutlinedButton.icon(
                        onPressed: () => flashProgramToPort(
                          context,
                          library,
                          registry,
                          p,
                          erase: true,
                        ),
                        icon: const Icon(Icons.restart_alt),
                        label: const Text('Стереть и записать…'),
                      ),
                      OutlinedButton.icon(
                        onPressed: () =>
                            eraseBoard(context, library, registry, p.path),
                        icon: const Icon(Icons.delete_forever),
                        label: const Text('Стереть всё'),
                      ),
                    ],
                  ),
                ],
              ),
            ),
          ),
        const SizedBox(height: 12),
        Card(
          color: t.colorScheme.surfaceContainerLow,
          child: Padding(
            padding: const EdgeInsets.all(14),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    const SizedBox(
                      width: 16,
                      height: 16,
                      child: CircularProgressIndicator(strokeWidth: 2),
                    ),
                    const SizedBox(width: 10),
                    Expanded(
                      child: Text(
                        'Поиск контроллеров',
                        style: t.textTheme.titleSmall,
                      ),
                    ),
                    TextButton.icon(
                      onPressed: registry.lanScanning ? null : registry.scanLan,
                      icon: const Icon(Icons.radar, size: 18),
                      label: const Text('Искать в сети'),
                    ),
                  ],
                ),
                const SizedBox(height: 8),
                Text(
                  [
                    if (serialSupported) '• USB: подключите плату кабелем',
                    '• Wi-Fi: mDNS ${registry.mdnsRunning ? 'работает' : (registry.mdnsError != null ? 'ошибка: ${registry.mdnsError}' : 'запускается')}',
                    if (registry.lanScanState.isNotEmpty)
                      '• Перебор адресов: ${registry.lanScanState}',
                    if (registry.manualHosts.isNotEmpty)
                      '• Адреса: ${registry.manualHosts.join(', ')}',
                  ].join('\n'),
                  style: t.textTheme.bodySmall,
                ),
              ],
            ),
          ),
        ),
      ],
    );
  }
}

class _DeviceTile extends StatelessWidget {
  const _DeviceTile({
    required this.device,
    required this.selected,
    required this.onTap,
    required this.onForget,
  });

  final PumpDevice device;
  final bool selected;
  final VoidCallback onTap;
  final VoidCallback onForget;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final st = device.status;
    final zap = device.zapStatus;
    final rap = device.rapture;
    final online = device.online;
    return Card(
      color: selected ? t.colorScheme.secondaryContainer : null,
      child: InkWell(
        borderRadius: BorderRadius.circular(12),
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.all(14),
          child: Row(
            children: [
              PumpDot(
                on: device.isRapture
                    ? (rap?.onCount ?? 0) > 0
                    : device.isZap
                    ? (zap?.onCount ?? 0) > 0
                    : st?.pumpOn == true,
                fault: device.isZap
                    ? (zap != null && zap.shed != 'none')
                    : st?.dryStop == true,
                icon: device.isRapture
                    ? Icons.dashboard_customize
                    : device.isZap
                    ? Icons.bolt
                    : Icons.water_drop,
                online: online,
                size: 36,
              ),
              const SizedBox(width: 14),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      device.name,
                      style: t.textTheme.titleMedium,
                      overflow: TextOverflow.ellipsis,
                    ),
                    const SizedBox(height: 2),
                    Text(
                      !online
                          ? 'нет связи'
                          : device.isRapture
                          ? (rap == null
                                ? '…'
                                : '${rap.preset.isEmpty ? 'Пресет' : rap.preset} · включено ${rap.onCount} из '
                                      '${rap.signals.where((s) => !s.isValue).length}')
                          : device.isZap
                          ? (zap == null
                                ? '…'
                                : 'Каналов вкл ${zap.onCount} из ${zap.channels.length}'
                                      '${zap.mv >= 0 ? ' · ${(zap.mv / 1000).toStringAsFixed(1)} В' : ''}'
                                      '${zap.shed != 'none' ? ' · разгрузка' : ''}')
                          : st == null
                          ? '…'
                          : st.isRunning
                          ? 'Работает · ${st.pressure ? 'давление есть' : 'нет давления'}'
                          : st.isStopped
                          ? 'Отключён · ${stopReasonText(st.stopReason)}'
                          : phaseTitle(st.phase),
                      style: t.textTheme.bodySmall,
                      overflow: TextOverflow.ellipsis,
                    ),
                    const SizedBox(height: 6),
                    Wrap(
                      spacing: 6,
                      runSpacing: 4,
                      children: [
                        if (serialSupported)
                          LinkChip(label: 'USB', active: device.hasUsb),
                        LinkChip(label: 'Wi-Fi', active: device.hasWifi),
                        // only boards a scan has seen (the S2 has no Bluetooth)
                        if (device.bleNearby)
                          LinkChip(label: 'Bluetooth', active: device.hasBle),
                        LinkChip(label: 'Интернет', active: device.hasCloud),
                      ],
                    ),
                  ],
                ),
              ),
              if (!device.hasUsb &&
                  !device.hasWifi &&
                  !device.hasBle &&
                  !device.hasCloud)
                IconButton(
                  tooltip: 'Забыть контроллер',
                  icon: const Icon(Icons.delete_outline),
                  onPressed: onForget,
                ),
            ],
          ),
        ),
      ),
    );
  }
}
