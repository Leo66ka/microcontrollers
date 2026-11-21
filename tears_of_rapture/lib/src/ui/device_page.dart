import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:file_selector/file_selector.dart';
import 'package:flutter/services.dart';
import 'package:shared_preferences/shared_preferences.dart';

import '../app_services.dart';
import '../device.dart';
import '../link/serial_link.dart';
import '../firmware.dart';
import '../link/link.dart';
import '../models.dart';
import '../online_releases.dart';
import 'programs_page.dart';
import 'pins_card.dart';
import 'rapture/led_studio.dart';
import 'rapture/preset_editor.dart';
import 'rapture/signals_panel.dart';
// import 'rapture/telegram_card.dart'; // Telegram hidden for now
import 'signal_card.dart';
import 'board_cloud_card.dart';
import 'rapture/modules_panel.dart';
import 'rapture/preset_bar.dart';
import 'rapture/timers_card.dart';
import 'widgets.dart';
import 'zap_view.dart';
import 'wifi_dialog.dart';

/// Full-screen page (narrow windows / phones).
class DevicePage extends StatelessWidget {
  const DevicePage({super.key, required this.device});

  final PumpDevice device;

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: device,
      builder: (context, _) => Scaffold(
        appBar: AppBar(title: Text(device.name)),
        body: DeviceView(device: device),
      ),
    );
  }
}

/// One panel of the controller page: a toggle button and the card it opens.
class _Panel {
  const _Panel(this.key, this.label, this.icon, this.build);
  final String key;
  final String label;
  final IconData icon;
  final Widget Function() build;
}

/// Everything about one controller.
class DeviceView extends StatefulWidget {
  const DeviceView({super.key, required this.device});

  final PumpDevice device;

  @override
  State<DeviceView> createState() => _DeviceViewState();
}

class _DeviceViewState extends State<DeviceView> {
  PumpDevice get d => widget.device;

  @override
  void initState() {
    super.initState();
    d.focus(true);
  }

  @override
  void dispose() {
    d.focus(false);
    super.dispose();
  }

  Future<void> _run(Future<void> Function() job, [String? done]) async {
    try {
      await job();
      if (done != null && mounted) showInfo(context, done);
    } catch (e) {
      if (mounted) showError(context, e);
    }
  }

  // ---------------------------------------------------------------- panels

  /// Open panels per program kind ("rapture" / "zap" / "pump"), kept in prefs.
  static final Map<String, Set<String>> _open = {};
  static const _defaultOpen = {'signals', 'zap_power', 'pump'};

  String get _kind => d.isRapture
      ? 'rapture'
      : d.isZap
      ? 'zap'
      : 'pump';

  Set<String> get _openNow => _open[_kind] ?? _defaultOpen;

  Future<void> _loadOpen() async {
    if (_open.containsKey(_kind)) return;
    try {
      final prefs = await SharedPreferences.getInstance();
      final l = prefs.getStringList('device_panels_$_kind');
      if (l != null && mounted) setState(() => _open[_kind] = l.toSet());
    } catch (_) {
      // no storage (tests): defaults
    }
  }

  void _toggle(String key) {
    final s = {..._openNow};
    s.contains(key) ? s.remove(key) : s.add(key);
    setState(() => _open[_kind] = s);
    SharedPreferences.getInstance()
        .then((p) => p.setStringList('device_panels_$_kind', s.toList()))
        .catchError((_) => false);
  }

  List<List<_Panel>> _rows() {
    // strips / matrices of a modular board: one studio each
    final strips = [
      for (final p in (d.preset?['pins'] as List? ?? const []))
        if (p is Map && p['type'] == 'ws2812') gpiosOf(p).first,
    ];
    final control = d.isRapture
        ? [
            _Panel(
              'signals',
              'Сигналы',
              Icons.toggle_on,
              () => SignalsPanel(device: d, run: _run),
            ),
            _Panel(
              'timers',
              'Таймеры',
              Icons.timer,
              () => TimersPanel(device: d, run: _run),
            ),
            _Panel(
              'modules',
              'Модули',
              Icons.extension,
              () => ModulesPanel(device: d, run: _run),
            ),
            for (final g in strips)
              _Panel(
                'studio$g',
                strips.length > 1 ? 'Лента GPIO$g' : 'Лента',
                Icons.palette,
                () => LedStudioCard(
                  key: ValueKey('studio$g'),
                  device: d,
                  gpio: g,
                  run: _run,
                ),
              ),
            _Panel(
              'screen',
              'Экран',
              Icons.monitor,
              () => _DisplayCard(device: d, run: _run, settings: false),
            ),
          ]
        : d.isZap
        ? [
            _Panel(
              'zap_power',
              'Питание',
              Icons.bolt,
              () => ZapPowerCard(device: d),
            ),
            _Panel(
              'inverter',
              'Инвертор',
              Icons.electrical_services,
              () => InverterCard(device: d),
            ),
            _Panel(
              'zap_channels',
              'Каналы',
              Icons.toggle_on,
              () => ZapChannelsCard(device: d, run: _run),
            ),
            _Panel(
              'screen',
              'Экран',
              Icons.monitor,
              () => _DisplayCard(device: d, run: _run, settings: false),
            ),
          ]
        : [
            _Panel('pump', 'Насос', Icons.water_drop, () => _pumpCard(context)),
            _Panel(
              'control',
              'Управление',
              Icons.tune,
              () => _controlCard(context),
            ),
            _Panel('inputs', 'Входы', Icons.input, () => _inputsCard(context)),
            _Panel('ulp', 'ULP', Icons.memory, () => _ulpCard(context)),
            _Panel(
              'screen',
              'Экран',
              Icons.monitor,
              () => _DisplayCard(device: d, run: _run, settings: false),
            ),
          ];
    final settings = [
      if (d.isRapture)
        _Panel(
          'constructor',
          'Конструктор',
          Icons.construction,
          () => PresetEditorCard(device: d, run: _run),
        )
      else if (d.isZap) ...[
        _Panel(
          'zap_settings',
          'Питание',
          Icons.bolt,
          () => ZapPowerSettingsCard(device: d, run: _run),
        ),
        _Panel(
          'inverter_settings',
          'Инвертор',
          Icons.electrical_services,
          () => InverterSettingsCard(device: d, run: _run),
        ),
      ] else ...[
        _Panel(
          'config',
          'Цикл',
          Icons.settings,
          () => _ConfigCard(device: d, run: _run),
        ),
        _Panel(
          'pins',
          'Пины',
          Icons.memory,
          () => PinsCard(device: d, run: _run),
        ),
      ],
      _Panel(
        'screen_settings',
        'Экран',
        Icons.monitor,
        () => _DisplayCard(device: d, run: _run, preview: false),
      ),
    ];
    final link = [
      _Panel('wifi', 'Wi-Fi', Icons.wifi, () => _wifiCard(context)),
      _Panel(
        'signal',
        'Сигнал и интернет',
        Icons.network_check,
        () => SignalCard(device: d),
      ),
      _Panel('cloud', 'Облако', Icons.cloud, () => BoardCloudCard(device: d)),
      _Panel(
        'firmware',
        'Прошивка',
        Icons.system_update,
        () => _FirmwareCard(device: d),
      ),
      _Panel(
        'device',
        'Контроллер',
        Icons.info_outline,
        () => Column(
          children: [
            if (d.info?.lastHang != null) _hangCard(context, d.info!.lastHang!),
            _deviceCard(context),
          ],
        ),
      ),
    ];
    final debug = [
      _Panel(
        'console',
        'Консоль',
        Icons.terminal,
        () => _ConsoleCard(device: d),
      ),
      _Panel('log', 'Журнал', Icons.receipt_long, () => _LogCard(device: d)),
    ];
    return [control, settings, link, debug];
  }

  static const _rowTitles = [
    'Управление',
    'Настройка',
    'Связь и плата',
    'Отладка',
  ];

  Widget _row(BuildContext context, int i, List<_Panel> panels, bool two) {
    final t = Theme.of(context);
    final open = _openNow;
    final shown = [
      for (final p in panels)
        if (open.contains(p.key))
          KeyedSubtree(key: ValueKey('panel_${p.key}'), child: p.build()),
    ];
    Widget body;
    if (shown.isEmpty) {
      body = const SizedBox.shrink();
    } else if (two && shown.length > 1) {
      // wide window: open panels side by side, in two columns
      body = Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Expanded(
            child: Column(
              children: [for (var k = 0; k < shown.length; k += 2) shown[k]],
            ),
          ),
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              children: [for (var k = 1; k < shown.length; k += 2) shown[k]],
            ),
          ),
        ],
      );
    } else {
      body = Column(children: shown);
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(4, 12, 4, 6),
          child: Text(
            _rowTitles[i],
            style: t.textTheme.labelLarge?.copyWith(
              color: t.colorScheme.onSurfaceVariant,
            ),
          ),
        ),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            for (final p in panels)
              FilterChip(
                avatar: Icon(p.icon, size: 18),
                label: Text(p.label),
                showCheckmark: false,
                selected: open.contains(p.key),
                onSelected: (_) => _toggle(p.key),
              ),
          ],
        ),
        const SizedBox(height: 6),
        body,
      ],
    );
  }

  @override
  Widget build(BuildContext context) {
    _loadOpen();
    return ListenableBuilder(
      listenable: d,
      builder: (context, _) => LayoutBuilder(
        builder: (context, box) {
          final two = box.maxWidth >= 1100;
          final rows = _rows();
          // A plain column (not a lazy list): cards above the viewport keep
          // their real height, so the page does not jump while scrolling.
          return SingleChildScrollView(
            padding: const EdgeInsets.all(16),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                _header(context),
                if (d.isRapture) PresetBar(device: d, run: _run),
                for (var i = 0; i < rows.length; i++)
                  _row(context, i, rows[i], two),
              ],
            ),
          );
        },
      ),
    );
  }

  /// What the board's hang protection recorded before its last restart.
  Widget _hangCard(BuildContext context, Map<String, dynamic> h) {
    final t = Theme.of(context);
    final up = (h['uptime_s'] as num?)?.toInt() ?? 0;
    final log = [for (final l in (h['log'] as List? ?? const [])) '$l'];
    return SectionCard(
      title: 'Перезапуск после зависания',
      icon: Icons.warning_amber,
      trailing: TextButton(
        onPressed: d.online
            ? () => _run(() async {
                await d.command('clear_hang');
                await d.refreshInfo();
              }, 'Отчёт удалён')
            : null,
        child: const Text('Забыть'),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text('${h['reason'] ?? '?'}', style: t.textTheme.bodyLarge),
          const SizedBox(height: 4),
          Text(
            [
              if (up > 0) 'проработал ${fmtDuration(up * 1000)}',
              'таких перезапусков с включения: ${h['count'] ?? 1}',
            ].join(' · '),
            style: t.textTheme.bodySmall,
          ),
          if ('${h['state'] ?? ''}'.isNotEmpty) ...[
            const SizedBox(height: 4),
            Text(
              'За секунду до этого: ${h['state']}',
              style: t.textTheme.bodySmall,
            ),
          ],
          if (log.isNotEmpty) ...[
            const SizedBox(height: 8),
            Text(
              'Последние строки журнала перед этим:',
              style: t.textTheme.bodySmall,
            ),
            const SizedBox(height: 4),
            Container(
              width: double.infinity,
              padding: const EdgeInsets.all(8),
              decoration: BoxDecoration(
                color: Colors.black,
                borderRadius: BorderRadius.circular(6),
              ),
              child: SelectableText(
                log.join('\n'),
                style: const TextStyle(
                  fontFamily: 'monospace',
                  fontSize: 12,
                  color: Colors.white70,
                ),
              ),
            ),
          ],
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- header

  Widget _header(BuildContext context) {
    final t = Theme.of(context);
    final info = d.info;
    return Card(
      child: Padding(
        padding: const EdgeInsets.all(16),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            LayoutBuilder(
              builder: (context, box) {
                final title = Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(d.name, style: t.textTheme.headlineSmall),
                    Text(
                      '${d.id}  ·  прошивка ${info?.fw ?? '?'}  ·  ${info?.model ?? ''}',
                      style: t.textTheme.bodySmall,
                    ),
                  ],
                );
                final links = SegmentedButton<LinkKind>(
                  showSelectedIcon: false,
                  segments: [
                    ButtonSegment(
                      value: LinkKind.usb,
                      label: const Text('USB'),
                      icon: const Icon(Icons.usb),
                      enabled: d.hasUsb,
                    ),
                    ButtonSegment(
                      value: LinkKind.wifi,
                      label: const Text('Wi-Fi'),
                      icon: const Icon(Icons.wifi),
                      enabled: d.hasWifi,
                    ),
                    // a board seen by a Bluetooth scan: choosing it connects
                    if (d.bleNearby)
                      ButtonSegment(
                        value: LinkKind.ble,
                        label: const Text('Bluetooth'),
                        icon: const Icon(Icons.bluetooth),
                      ),
                    if (d.hasCloud)
                      ButtonSegment(
                        value: LinkKind.cloud,
                        label: const Text('Интернет'),
                        icon: const Icon(Icons.cloud),
                      ),
                  ],
                  selected: {d.link?.kind ?? d.preferred},
                  emptySelectionAllowed: true,
                  onSelectionChanged: (s) {
                    d.setPreferred(s.first);
                    if (s.first == LinkKind.ble && !d.hasBle) {
                      AppServices.registry?.connectBle(d);
                    }
                  },
                );
                // Narrow screen (phone): the link buttons go under the name.
                if (box.maxWidth < 600) {
                  return Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      title,
                      const SizedBox(height: 12),
                      SizedBox(width: double.infinity, child: links),
                    ],
                  );
                }
                return Row(
                  children: [
                    Expanded(child: title),
                    links,
                  ],
                );
              },
            ),
            const SizedBox(height: 8),
            Row(
              children: [
                Icon(
                  d.online ? Icons.check_circle : Icons.error_outline,
                  size: 16,
                  color: d.online
                      ? const Color(0xFF2ECC71)
                      : t.colorScheme.error,
                ),
                const SizedBox(width: 6),
                Expanded(
                  child: Text(
                    d.online
                        ? 'на связи через ${d.link?.kind.label} (${d.link?.address})'
                              '${d.info?.lastHang != null ? '  ·  ⚠ был перезапуск после зависания (см. «Контроллер»)' : ''}'
                        : 'нет связи${d.lastError != null ? ': ${d.lastError}' : ''}',
                    style: t.textTheme.bodySmall,
                  ),
                ),
              ],
            ),
          ],
        ),
      ),
    );
  }

  // ---------------------------------------------------------------- pump

  Widget _pumpCard(BuildContext context) {
    final t = Theme.of(context);
    final st = d.status;
    if (st == null) {
      return const SectionCard(
        title: 'Насос',
        icon: Icons.water_drop,
        child: LinearProgressIndicator(),
      );
    }
    final cfg = d.activeConfig;
    final red = t.colorScheme.error;

    // line under the title
    String detail;
    Color? detailColor;
    double? progress;
    if (st.isRunning) {
      if (st.pressure) {
        detail =
            'Давление есть (${d.gpio('pressure')}) · работает ${fmtDuration(st.phaseMs)}';
      } else {
        detail =
            'Нет давления ${fmtDuration(st.noPressureMs)}: отключится через ${fmtDuration(st.shutdownInMs)}';
        detailColor = t.colorScheme.tertiary;
        if (cfg != null && cfg.checkMs > 0) {
          progress = (st.noPressureMs / cfg.checkMs).clamp(0.0, 1.0);
        }
      }
      if (cfg != null && cfg.maxRunMs > 0) {
        final left = cfg.maxRunMs - st.phaseMs;
        detail +=
            '\nМаксимальное время работы: осталось ${fmtDuration(left < 0 ? 0 : left)}';
      }
      if (cfg != null && cfg.adcMinMv > 0) {
        final forced = st.startReason == 'button' || st.startReason == 'app';
        if (forced) {
          detail +=
              '\nУровень ${d.gpio('adc')} не учитывается (принудительный пуск)';
        } else if (st.lowLevelMs > 0) {
          final left = cfg.adcDelayMs - st.lowLevelMs;
          detail +=
              '\nНизкий уровень ${d.gpio('adc')} (${st.analogMv} мВ < ${cfg.adcMinMv}): отключится через ${fmtDuration(left < 0 ? 0 : left)}';
          detailColor = t.colorScheme.tertiary;
        }
      }
    } else if (st.isStopped) {
      detail = st.pauseLeftMs > 0
          ? 'Перезапуск через ${fmtDuration(st.pauseLeftMs)}'
          : 'Ждёт пуска кнопкой (${d.gpio('button')}) или из приложения';
      detailColor = st.dryStop ? red : null;
      if (cfg != null && cfg.pauseMs > 0) {
        progress = (1 - st.pauseLeftMs / cfg.pauseMs).clamp(0.0, 1.0);
      }
    } else {
      detail = 'Пуск запрещён, включите режим «Авто»';
    }

    return SectionCard(
      title: 'Насос',
      icon: Icons.water_drop,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              PumpDot(
                on: st.pumpOn,
                fault: st.dryStop,
                online: d.online,
                size: 84,
              ),
              const SizedBox(width: 20),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      st.pumpOn ? 'РАБОТАЕТ' : 'ОТКЛЮЧЁН',
                      style: t.textTheme.headlineMedium?.copyWith(
                        fontWeight: FontWeight.w600,
                        color: st.dryStop ? red : null,
                      ),
                    ),
                    Text(
                      st.isRunning
                          ? startReasonText(st.startReason)
                          : st.isStopped
                          ? stopReasonText(st.stopReason)
                          : phaseTitle(st.phase),
                      style: t.textTheme.titleSmall,
                    ),
                    const SizedBox(height: 6),
                    Text(detail, style: TextStyle(color: detailColor)),
                  ],
                ),
              ),
            ],
          ),
          if (progress != null) ...[
            const SizedBox(height: 12),
            LinearProgressIndicator(
              value: progress,
              color: st.isRunning ? t.colorScheme.tertiary : null,
            ),
          ],
          const SizedBox(height: 12),
          _CycleDiagram(device: d),
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- control

  Widget _controlCard(BuildContext context) {
    final st = d.status;
    final enabled = d.online && st != null;
    final auto = st?.isAuto ?? true;
    return SectionCard(
      title: 'Управление',
      icon: Icons.tune,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          SegmentedButton<bool>(
            segments: const [
              ButtonSegment(
                value: true,
                label: Text('Авто'),
                icon: Icon(Icons.autorenew),
              ),
              ButtonSegment(
                value: false,
                label: Text('Выкл'),
                icon: Icon(Icons.power_settings_new),
              ),
            ],
            selected: {auto},
            onSelectionChanged: enabled
                ? (s) => _run(() => d.setMode(s.first))
                : null,
          ),
          const SizedBox(height: 12),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              FilledButton.icon(
                onPressed: enabled && auto
                    ? () => _run(
                        d.start,
                        'Насос запущен: работает до условия отключения',
                      )
                    : null,
                icon: const Icon(Icons.play_arrow),
                label: Text(st?.isRunning == true ? 'Перезапустить' : 'Пуск'),
              ),
              OutlinedButton.icon(
                onPressed: enabled && st.isRunning
                    ? () => _run(d.stop, 'Насос остановлен')
                    : null,
                icon: const Icon(Icons.stop),
                label: const Text('Стоп'),
              ),
            ],
          ),
          const SizedBox(height: 8),
          Text(
            '«Пуск» и кнопка (${d.gpio('button')}) включают насос сразу (даже во время паузы); он работает, '
            'пока не выполнится условие отключения. «Выкл» запрещает насос совсем.',
            style: Theme.of(context).textTheme.bodySmall,
          ),
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- inputs

  Widget _inputsCard(BuildContext context) {
    final st = d.status;
    if (st == null) return const SizedBox.shrink();
    return SectionCard(
      title: 'Входы и выход',
      icon: Icons.settings_input_component,
      child: Wrap(
        spacing: 8,
        runSpacing: 8,
        children: [
          InputLamp(
            pin: 14,
            title: 'Давление гидрофора',
            active: st.pressure,
            text: st.pressure ? 'ЕСТЬ' : 'нет',
          ),
          InputLamp(
            pin: 10,
            title: 'Кнопка пуска',
            active: st.startBtn,
            text: st.startBtn ? 'нажата' : '—',
          ),
          InputLamp(
            pin: 15,
            title: 'Выход: насос',
            active: st.pumpOn,
            text: st.pumpOn ? 'ВКЛ' : 'выкл',
          ),
          InputLamp(
            pin: 8,
            title: 'Состояние',
            active: st.stateOn,
            text: st.stateOn ? 'включено' : 'выключено',
          ),
          InputLamp(
            pin: 13,
            title: 'Аналоговый вход',
            active: st.analogOk,
            text: st.analogRaw < 0
                ? '—'
                : (st.analogMv >= 0 ? '${st.analogMv} мВ' : '${st.analogRaw}'),
          ),
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- ULP

  Widget _ulpCard(BuildContext context) {
    final st = d.status;
    final t = Theme.of(context);
    if (st == null) return const SizedBox.shrink();
    return SectionCard(
      title: 'Ядра и счётчики',
      icon: Icons.memory,
      child: Column(
        children: [
          KV(
            'ULP-RISC-V (насос)',
            st.ulpAlive ? 'работает · такт ${st.ulpHeartbeat}' : 'НЕ ОТВЕЧАЕТ',
            color: st.ulpAlive ? null : t.colorScheme.error,
          ),
          KV('ULP работает без перерыва', fmtDuration(st.ulpUptimeMs)),
          KV(
            'Основное ядро (Wi-Fi, USB, экран)',
            'работает ${fmtDuration(st.mainUptimeMs)}',
          ),
          KV(
            'После перезагрузки основного ядра',
            st.ulpAttached
                ? 'ULP продолжил работу, насос не прерывался'
                : 'ULP запущен заново',
          ),
          if (d.info != null)
            KV(
              'Причина последнего старта',
              resetReasonText(d.info!.resetReason),
            ),
          KV('Пусков насоса', '${st.starts}'),
          KV(
            'Отключений без давления',
            '${st.dryCount}',
            color: st.dryCount > 0 ? t.colorScheme.error : null,
          ),
          KV(
            'Отключений по низкому уровню (${d.gpio('adc')})',
            '${st.lowCount}',
            color: st.lowCount > 0 ? t.colorScheme.error : null,
          ),
          KV('Насос разрешён всего', fmtDuration(st.totalOnS * 1000)),
        ],
      ),
    );
  }

  // ---------------------------------------------------------------- Wi-Fi

  Widget _wifiCard(BuildContext context) {
    final t = Theme.of(context);
    final w = d.info?.wifi;
    final canEdit = d.online;
    return SectionCard(
      title: 'Wi-Fi контроллера',
      icon: Icons.wifi,
      trailing: IconButton(
        tooltip: 'Обновить',
        icon: const Icon(Icons.refresh),
        onPressed: d.online ? () => _run(() => d.refreshInfo()) : null,
      ),
      child: w == null
          ? const Text('…')
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    Icon(
                      w.connected ? Icons.wifi : Icons.wifi_off,
                      size: 18,
                      color: w.connected
                          ? const Color(0xFF2ECC71)
                          : t.colorScheme.outline,
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Text(
                        w.connected
                            ? 'Подключён к «${w.ssid}» · ${w.ip} · ${w.rssi} dBm'
                            : w.ssid.isNotEmpty
                            ? 'Подключается к «${w.ssid}»…'
                            : w.saved.isEmpty
                            ? 'Сети не настроены'
                            : 'Ни одной сохранённой сети рядом, ищет…',
                        style: t.textTheme.bodyMedium,
                      ),
                    ),
                  ],
                ),
                if (w.connected)
                  Padding(
                    padding: const EdgeInsets.only(left: 26, top: 2),
                    child: Text(
                      d.hasWifi
                          ? 'Приложение на связи с ним по Wi-Fi: можно отключать USB'
                          : 'Приложение подключается к нему по Wi-Fi…',
                      style: t.textTheme.bodySmall,
                    ),
                  ),
                if (w.apActive)
                  Padding(
                    padding: const EdgeInsets.only(left: 26, top: 2),
                    child: Text(
                      'Своя точка доступа: ${w.apSsid} · пароль tears1234 · ${w.apIp}',
                      style: t.textTheme.bodySmall,
                    ),
                  ),
                const SizedBox(height: 12),
                Text(
                  'Сохранённые сети (${w.saved.length} из ${w.maxSaved}). '
                  'Контроллер сам подключается к самой сильной из них.',
                  style: t.textTheme.bodySmall,
                ),
                const SizedBox(height: 4),
                for (final n in w.saved)
                  ListTile(
                    dense: true,
                    contentPadding: EdgeInsets.zero,
                    leading: Icon(
                      n.ssid == w.ssid && w.connected
                          ? Icons.check_circle
                          : Icons.wifi_lock,
                      color: n.ssid == w.ssid && w.connected
                          ? const Color(0xFF2ECC71)
                          : null,
                    ),
                    title: Text(n.ssid),
                    subtitle: Text(
                      n.ssid == w.ssid
                          ? (w.connected ? 'подключён' : 'подключается…')
                          : (n.secure ? 'с паролем' : 'открытая'),
                    ),
                    trailing: Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        if (!(n.ssid == w.ssid && w.connected))
                          TextButton(
                            onPressed: canEdit
                                ? () => _run(
                                    () => d.connectWifi(n.ssid),
                                    'Контроллер переключается на «${n.ssid}»',
                                  )
                                : null,
                            child: const Text('Подключиться'),
                          ),
                        IconButton(
                          tooltip: 'Удалить из контроллера',
                          icon: const Icon(Icons.delete_outline),
                          onPressed: canEdit
                              ? () => _confirmRemove(context, n.ssid, w)
                              : null,
                        ),
                      ],
                    ),
                  ),
                const SizedBox(height: 8),
                Wrap(
                  spacing: 8,
                  runSpacing: 8,
                  children: [
                    FilledButton.tonalIcon(
                      onPressed: canEdit && w.saved.length < w.maxSaved
                          ? () => showDialog(
                              context: context,
                              builder: (_) => WifiDialog(device: d),
                            )
                          : null,
                      icon: const Icon(Icons.add),
                      label: const Text('Добавить сеть'),
                    ),
                  ],
                ),
                if (!d.hasUsb && d.hasWifi)
                  Padding(
                    padding: const EdgeInsets.only(top: 8),
                    child: Text(
                      'Сейчас связь только по Wi-Fi: если удалить или сменить текущую сеть, контроллер может пропасть '
                      'из приложения, пока не подключится к другой.',
                      style: t.textTheme.bodySmall?.copyWith(
                        color: t.colorScheme.tertiary,
                      ),
                    ),
                  ),
              ],
            ),
    );
  }

  Future<void> _confirmRemove(
    BuildContext context,
    String ssid,
    WifiInfo w,
  ) async {
    final current = ssid == w.ssid && w.connected;
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text('Удалить «$ssid»?'),
        content: Text(
          current
              ? 'Контроллер сейчас подключён к этой сети: он отключится и попробует другие сохранённые сети '
                    '(или поднимет свою точку доступа).'
              : 'Контроллер забудет эту сеть и её пароль.',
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
    if (ok == true) {
      await _run(() => d.removeWifi(ssid), 'Сеть «$ssid» удалена');
    }
  }

  // ---------------------------------------------------------------- device

  Widget _deviceCard(BuildContext context) {
    final info = d.info;
    return SectionCard(
      title: 'Контроллер',
      icon: Icons.developer_board,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (info != null) ...[
            KV('ID', info.id),
            KV(
              'Прошивка',
              '${info.fw} (сборка ${info.build}, ESP-IDF ${info.idf})',
            ),
            KV(
              'Свободно памяти',
              '${(info.freeHeap / 1024).toStringAsFixed(0)} КБ',
            ),
            const SizedBox(height: 8),
          ],
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              OutlinedButton.icon(
                onPressed: d.online ? () => _rename(context) : null,
                icon: const Icon(Icons.edit),
                label: const Text('Переименовать'),
              ),
              OutlinedButton.icon(
                onPressed: d.online
                    ? () => _run(
                        () => d.command('reboot'),
                        'Основное ядро перезагружается, ULP работает',
                      )
                    : null,
                icon: const Icon(Icons.restart_alt),
                label: const Text('Перезагрузить основное ядро'),
              ),
              OutlinedButton.icon(
                onPressed: d.online
                    ? () => _run(
                        () => d.command('stall', args: {'ms': 5000}),
                        'Основное ядро зависло на 5 с: смотрите, насос управляется дальше',
                      )
                    : null,
                icon: const Icon(Icons.hourglass_bottom),
                label: const Text('Тест: зависание на 5 с'),
              ),
            ],
          ),
          const SizedBox(height: 16),
          Text(
            'Перепрошивка и сброс',
            style: Theme.of(context).textTheme.titleSmall,
          ),
          const SizedBox(height: 6),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              if (d.canUpdateOverWifi && AppServices.library != null)
                FilledButton.tonalIcon(
                  onPressed: () =>
                      flashProgramOverWifi(context, AppServices.library!, d),
                  icon: const Icon(Icons.wifi_tethering),
                  label: const Text('Записать программу по Wi-Fi…'),
                ),
              if ((d.hasUsb || d.hasWifi) && AppServices.library != null)
                FilledButton.tonalIcon(
                  onPressed: () => backupBoard(
                    context,
                    AppServices.library!,
                    AppServices.registry!,
                    d,
                  ),
                  icon: const Icon(Icons.save_alt),
                  label: const Text('Сохранить прошивку с настройками…'),
                ),
              if (d.hasUsb && AppServices.library != null) ...[
                FilledButton.tonalIcon(
                  onPressed: () => flashProgramToPort(
                    context,
                    AppServices.library!,
                    AppServices.registry!,
                    SerialPortInfo(d.usb!.path, espressifVid, null, d.name),
                    erase: true,
                  ),
                  icon: const Icon(Icons.restart_alt),
                  label: const Text('Стереть и записать программу (USB)…'),
                ),
                OutlinedButton.icon(
                  onPressed: () => restoreBoard(
                    context,
                    AppServices.library!,
                    AppServices.registry!,
                    d.usb!.path,
                    name: d.name,
                  ),
                  icon: const Icon(Icons.upload_file),
                  label: const Text('Восстановить из файла (USB)…'),
                ),
                OutlinedButton.icon(
                  style: OutlinedButton.styleFrom(
                    foregroundColor: Theme.of(context).colorScheme.error,
                  ),
                  onPressed: () => eraseBoard(
                    context,
                    AppServices.library!,
                    AppServices.registry!,
                    d.usb!.path,
                    name: d.name,
                  ),
                  icon: const Icon(Icons.delete_forever),
                  label: const Text('Стереть всё (USB)…'),
                ),
              ],
              OutlinedButton.icon(
                onPressed: d.online
                    ? () => factoryResetDevice(context, d)
                    : null,
                icon: const Icon(Icons.settings_backup_restore),
                label: const Text('Сбросить настройки…'),
              ),
            ],
          ),
          if (!d.hasUsb)
            Padding(
              padding: const EdgeInsets.only(top: 6),
              child: Text(
                'Сейчас связь только по Wi-Fi: другую программу можно записать по воздуху, настройки — сбросить. '
                'Полностью стереть память (вместе с программой) — только кабелем.',
                style: Theme.of(context).textTheme.bodySmall,
              ),
            ),
        ],
      ),
    );
  }

  Future<void> _rename(BuildContext context) async {
    final ctrl = TextEditingController(text: d.name);
    final name = await showDialog<String>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Имя контроллера'),
        content: TextField(
          controller: ctrl,
          autofocus: true,
          maxLength: 31,
          onSubmitted: (v) => Navigator.pop(ctx, v),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, ctrl.text),
            child: const Text('Сохранить'),
          ),
        ],
      ),
    );
    if (name != null && name.trim().isNotEmpty) {
      await _run(() => d.rename(name.trim()));
    }
  }
}

// ------------------------------------------------------------------ settings

class _ConfigCard extends StatefulWidget {
  const _ConfigCard({required this.device, required this.run});

  final PumpDevice device;
  final Future<void> Function(Future<void> Function(), [String?]) run;

  @override
  State<_ConfigCard> createState() => _ConfigCardState();
}

class _ConfigCardState extends State<_ConfigCard> {
  final _check = TextEditingController();
  final _maxRun = TextEditingController();
  final _pause = TextEditingController();
  final _debounce = TextEditingController();
  final _adcMin = TextEditingController();
  final _adcDelay = TextEditingController();
  bool _adcOn = false;
  PumpConfig? _loaded;

  void _fill(PumpConfig c) {
    _loaded = c;
    _check.text = _num(c.checkMs / 1000);
    _maxRun.text = _num(c.maxRunMs / 60000);
    _pause.text = _num(c.pauseMs / 60000);
    _debounce.text = '${c.debounceMs}';
    _adcOn = c.adcMinMv > 0;
    _adcMin.text = c.adcMinMv > 0
        ? '${c.adcMinMv}'
        : (_adcMin.text.isEmpty ? '1000' : _adcMin.text);
    _adcDelay.text = _num(c.adcDelayMs / 1000);
  }

  static String _num(double v) =>
      v == v.roundToDouble() ? v.toInt().toString() : v.toStringAsFixed(1);
  int _ms(TextEditingController c, int unitMs) {
    final v = double.tryParse(c.text.replaceAll(',', '.')) ?? 0;
    return (v * unitMs).round();
  }

  String _human(PumpConfig a) =>
      'отключение без давления через ${fmtDuration(a.checkMs)}, '
      'максимум работы ${a.maxRunMs == 0 ? 'без ограничения' : fmtDuration(a.maxRunMs)}, '
      'перезапуск ${a.pauseMs == 0 ? 'только вручную' : 'через ${fmtDuration(a.pauseMs)}'}, '
      'уровень ${widget.device.gpio('adc')} ${a.adcMinMv == 0 ? 'не учитывается' : 'не ниже ${a.adcMinMv} мВ (${fmtDuration(a.adcDelayMs)})'}';

  @override
  Widget build(BuildContext context) {
    final cfg = widget.device.config;
    if (cfg != null && _loaded == null) _fill(cfg);
    final active = widget.device.activeConfig;
    final t = Theme.of(context);

    Widget field(
      String label,
      TextEditingController c,
      String suffix,
      String help,
    ) => Padding(
      padding: const EdgeInsets.only(bottom: 10),
      child: TextField(
        controller: c,
        keyboardType: const TextInputType.numberWithOptions(decimal: true),
        decoration: InputDecoration(
          labelText: label,
          suffixText: suffix,
          helperText: help,
          isDense: true,
        ),
      ),
    );

    return SectionCard(
      title: 'Условия работы насоса',
      icon: Icons.settings,
      trailing: IconButton(
        tooltip: 'Загрузить с контроллера',
        icon: const Icon(Icons.download),
        onPressed: () => widget.run(() async {
          await widget.device.refreshConfig();
          if (widget.device.config != null) {
            setState(() => _fill(widget.device.config!));
          }
        }),
      ),
      child: cfg == null
          ? const LinearProgressIndicator()
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text('Условие отключения', style: t.textTheme.titleSmall),
                const SizedBox(height: 6),
                field(
                  'Время ожидания давления',
                  _check,
                  'с',
                  'если за это время ${widget.device.gpio('pressure')} не покажет давление — насос отключается (5…3600 с)',
                ),
                Text('Дополнительно', style: t.textTheme.titleSmall),
                const SizedBox(height: 6),
                field(
                  'Максимальное время работы',
                  _maxRun,
                  'мин',
                  '0 — без ограничения (1…1440 мин)',
                ),
                field(
                  'Пауза перед перезапуском',
                  _pause,
                  'мин',
                  'после отключения насос сам запустится снова; 0 — ждать кнопку или приложение',
                ),
                Text(
                  'Уровень на аналоговом входе ${widget.device.gpio('adc')}',
                  style: t.textTheme.titleSmall,
                ),
                SwitchListTile(
                  contentPadding: EdgeInsets.zero,
                  dense: true,
                  value: _adcOn,
                  onChanged: (v) => setState(() => _adcOn = v),
                  title: const Text('Отключать насос при низком уровне'),
                  subtitle: Text(
                    'как при отсутствии давления: пауза, потом перезапуск. '
                    'Не действует при принудительном пуске (кнопка ${widget.device.gpio('button')} / «Пуск»). '
                    'Сейчас: ${widget.device.status?.analogMv ?? '—'} мВ',
                  ),
                ),
                if (_adcOn) ...[
                  field(
                    'Минимальный уровень',
                    _adcMin,
                    'мВ',
                    'ниже — насос отключается (1…5000 мВ)',
                  ),
                  field(
                    'Задержка',
                    _adcDelay,
                    'с',
                    'уровень должен быть ниже минимума столько времени подряд',
                  ),
                ],
                field(
                  'Фильтр дребезга датчика давления',
                  _debounce,
                  'мс',
                  '20…10000 мс',
                ),
                FilledButton.icon(
                  onPressed: widget.device.online
                      ? () => widget.run(() async {
                          await widget.device.saveConfig(
                            PumpConfig(
                              mode: cfg.mode,
                              checkMs: _ms(_check, 1000),
                              maxRunMs: _ms(_maxRun, 60000),
                              pauseMs: _ms(_pause, 60000),
                              debounceMs: _ms(_debounce, 1),
                              adcMinMv: _adcOn
                                  ? _ms(_adcMin, 1).clamp(1, 5000)
                                  : 0,
                              adcDelayMs: _ms(_adcDelay, 1000),
                            ),
                          );
                          // the ULP may have clamped values: show what it really uses
                          if (widget.device.config != null) {
                            setState(() => _fill(widget.device.config!));
                          }
                        }, 'Сохранено в контроллере (общая память ULP и флеш)')
                      : null,
                  icon: const Icon(Icons.save),
                  label: const Text('Сохранить'),
                ),
                if (active != null) ...[
                  const SizedBox(height: 10),
                  Text(
                    'ULP сейчас использует: ${_human(active)}. '
                    'Недопустимые значения ULP сам приводит к допустимым.',
                    style: t.textTheme.bodySmall,
                  ),
                ],
              ],
            ),
    );
  }
}

/// Small text diagram of the cycle.
class _CycleDiagram extends StatelessWidget {
  const _CycleDiagram({required this.device});

  final PumpDevice device;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return Container(
      width: double.infinity,
      padding: const EdgeInsets.all(10),
      decoration: BoxDecoration(
        color: t.colorScheme.surfaceContainerHighest.withValues(alpha: 0.5),
        borderRadius: BorderRadius.circular(8),
      ),
      child: Text(
        'Питание → насос включён (${device.gpio('pump')})\n'
        'Нет давления (${device.gpio('pressure')}) дольше времени ожидания → насос выкл.\n'
        'Давление появилось → отсчёт начинается заново\n'
        'После отключения: пауза → снова пуск (или ждать кнопку)\n'
        'Кнопка ${device.gpio('button')} / «Пуск» → насос сразу включён',
        style: t.textTheme.bodySmall?.copyWith(
          fontFamily: 'Menlo',
          height: 1.4,
        ),
      ),
    );
  }
}

// ------------------------------------------------------------------ console

class _ConsoleCard extends StatefulWidget {
  const _ConsoleCard({required this.device});

  final PumpDevice device;

  @override
  State<_ConsoleCard> createState() => _ConsoleCardState();
}

class _ConsoleCardState extends State<_ConsoleCard> {
  final _ctrl = TextEditingController(text: '{"cmd":"status"}');
  String _out = '';

  Future<void> _send() async {
    Map<String, dynamic> req;
    try {
      req = (jsonDecode(_ctrl.text) as Map).cast<String, dynamic>();
    } catch (_) {
      // allow just a command name: "status"
      req = {'cmd': _ctrl.text.trim()};
    }
    final cmd = req.remove('cmd') as String? ?? '';
    req.remove('id');
    try {
      final d = await widget.device.command(
        cmd,
        args: req,
        timeout: const Duration(seconds: 15),
      );
      setState(() => _out = const JsonEncoder.withIndent('  ').convert(d));
    } catch (e) {
      setState(() => _out = 'Ошибка: $e');
    }
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return SectionCard(
      title: 'Консоль команд',
      icon: Icons.terminal,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Expanded(
                child: TextField(
                  controller: _ctrl,
                  style: const TextStyle(fontFamily: 'Menlo', fontSize: 13),
                  decoration: const InputDecoration(
                    isDense: true,
                    hintText: '{"cmd":"status"}',
                  ),
                  onSubmitted: (_) => _send(),
                ),
              ),
              const SizedBox(width: 8),
              FilledButton(
                onPressed: widget.device.online ? _send : null,
                child: const Text('Отправить'),
              ),
            ],
          ),
          const SizedBox(height: 6),
          Wrap(
            spacing: 6,
            children: [
              for (final c in [
                'info',
                'status',
                'get_config',
                'wifi_scan',
                'ping',
              ])
                ActionChip(
                  label: Text(c),
                  onPressed: () {
                    _ctrl.text = '{"cmd":"$c"}';
                    _send();
                  },
                ),
            ],
          ),
          if (_out.isNotEmpty) ...[
            const SizedBox(height: 8),
            Container(
              constraints: const BoxConstraints(maxHeight: 260),
              padding: const EdgeInsets.all(10),
              decoration: BoxDecoration(
                color: t.colorScheme.surfaceContainerHighest,
                borderRadius: BorderRadius.circular(8),
              ),
              child: SingleChildScrollView(
                child: SelectableText(
                  _out,
                  style: const TextStyle(fontFamily: 'Menlo', fontSize: 12),
                ),
              ),
            ),
          ],
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ log

class _LogCard extends StatefulWidget {
  const _LogCard({required this.device});

  final PumpDevice device;

  @override
  State<_LogCard> createState() => _LogCardState();
}

class _LogCardState extends State<_LogCard> {
  final _scroll = ScrollController();
  bool _follow = true;

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final lines = widget.device.log.toList();
    if (_follow) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (_scroll.hasClients) {
          _scroll.jumpTo(_scroll.position.maxScrollExtent);
        }
      });
    }
    String two(int v) => v.toString().padLeft(2, '0');
    return SectionCard(
      title: 'Лог',
      icon: Icons.receipt_long,
      trailing: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Text('следить', style: t.textTheme.bodySmall),
          Switch(value: _follow, onChanged: (v) => setState(() => _follow = v)),
          IconButton(
            tooltip: 'Копировать',
            icon: const Icon(Icons.copy),
            onPressed: () => Clipboard.setData(
              ClipboardData(text: lines.map((l) => l.text).join('\n')),
            ),
          ),
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (!widget.device.hasUsb)
            Text(
              'Лог контроллера идёт только по USB. Сейчас видны только события приложения.',
              style: t.textTheme.bodySmall,
            ),
          Container(
            height: 320,
            decoration: BoxDecoration(
              color: Colors.black,
              borderRadius: BorderRadius.circular(8),
            ),
            padding: const EdgeInsets.all(8),
            child: ListView.builder(
              controller: _scroll,
              itemCount: lines.length,
              itemBuilder: (_, i) {
                final l = lines[i];
                final color = l.fromApp
                    ? const Color(0xFF7FDBFF)
                    : l.text.startsWith('E ')
                    ? const Color(0xFFFF6B6B)
                    : l.text.startsWith('W ')
                    ? const Color(0xFFFFD166)
                    : const Color(0xFFCCCCCC);
                return Text(
                  '${two(l.time.hour)}:${two(l.time.minute)}:${two(l.time.second)}  ${l.text}',
                  style: TextStyle(
                    fontFamily: 'Menlo',
                    fontSize: 12,
                    color: color,
                  ),
                );
              },
            ),
          ),
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ firmware update

class _FirmwareCard extends StatefulWidget {
  const _FirmwareCard({required this.device});

  final PumpDevice device;

  @override
  State<_FirmwareCard> createState() => _FirmwareCardState();
}

class _FirmwareCardState extends State<_FirmwareCard> {
  FirmwareImage? _img;
  String? _fileError;
  String? _result;
  bool _resultOk = true;

  PumpDevice get d => widget.device;

  OnlineRelease? _online;
  String? _onlineErr;

  @override
  void initState() {
    super.initState();
    _loadOnline();
  }

  Future<void> _loadOnline({bool force = false}) async {
    try {
      final r = await OnlineRelease.latest(force: force);
      if (mounted) {
        setState(() {
          _online = r;
          _onlineErr = null;
        });
      }
    } catch (e) {
      if (mounted) {
        setState(() => _onlineErr = 'нет связи с выпусками в интернете');
      }
    }
  }

  Future<void> _updateOnline(OnlineRelease r, String url) async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: Text('Обновить до ${r.version}?'),
        content: Text(
          'Контроллер «${d.name}» сам скачает rapture ${r.version} из интернета и перезагрузится. '
          'Работает и через облако, из любого места.\n\n'
          'Насосом всё это время управляет ULP. Если новая прошивка не запустится или не подключится к Wi-Fi, '
          'контроллер сам вернёт прежнюю.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Обновить'),
          ),
        ],
      ),
    );
    if (ok != true) return;
    try {
      final msg = await d.updateFromUrl(url, r.version);
      if (mounted) {
        setState(() {
          _result = msg;
          _resultOk = true;
        });
      }
    } catch (e) {
      if (mounted) {
        setState(() {
          _result = '$e';
          _resultOk = false;
        });
      }
    }
  }

  Widget _onlineRow(ThemeData t, DeviceInfo? info) {
    final r = _online;
    if (info == null || info.project != 'rapture') {
      return const SizedBox.shrink();
    }
    if (r == null) {
      return _onlineErr == null
          ? const SizedBox.shrink()
          : Text(_onlineErr!, style: t.textTheme.bodySmall);
    }
    final target = info.chipTarget;
    final url = target == null ? null : r.urlFor(target);
    final newer = compareVersions(r.version, info.fw) > 0;
    // "ota_url" is in rapture 1.0.16 and later
    final can = compareVersions(info.fw, '1.0.16') >= 0;
    return Padding(
      padding: const EdgeInsets.only(bottom: 8),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          KV(
            'В интернете',
            '${r.version}${r.date.isEmpty ? '' : ' от ${r.date}'}',
          ),
          if (!newer)
            Text(
              'На контроллере последняя версия.',
              style: t.textTheme.bodySmall,
            )
          else if (url == null)
            Text(
              'Для этой платы (${target ?? '?'}) файла в выпуске нет.',
              style: t.textTheme.bodySmall,
            )
          else if (!can)
            Text(
              'Обновление из интернета умеет rapture 1.0.16 и новее: эту плату один раз обновите по Wi-Fi или кабелю.',
              style: t.textTheme.bodySmall?.copyWith(
                color: t.colorScheme.tertiary,
              ),
            )
          else
            FilledButton.icon(
              onPressed: d.link == null ? null : () => _updateOnline(r, url),
              icon: const Icon(Icons.cloud_download),
              label: Text('Обновить через интернет до ${r.version}'),
            ),
        ],
      ),
    );
  }

  Future<void> _pick() async {
    const group = XTypeGroup(label: 'Прошивка ESP32', extensions: ['bin']);
    final file = await openFile(
      acceptedTypeGroups: [group],
      confirmButtonText: 'Выбрать',
    );
    if (file == null) return;
    final bytes = await file.readAsBytes();
    setState(() {
      _result = null;
      try {
        _img = FirmwareImage.parse(bytes, file.name);
        _fileError = null;
        final max = d.info?.otaMaxSize ?? 0;
        if (max > 0 && bytes.length > max) {
          _fileError =
              'файл больше слота прошивки (${max ~/ 1024} КБ): '
              'прошейте плату по кабелю, полной прошивкой';
          _img = null;
        }
      } on FormatException catch (e) {
        _img = null;
        _fileError = e.message;
      }
    });
  }

  Future<void> _update() async {
    final img = _img!;
    final current = d.info?.project ?? '';
    final other = current.isNotEmpty && img.project != current;
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Обновить прошивку?'),
        content: Text(
          '${other ? 'ВНИМАНИЕ: это другая программа «${img.project}» (сейчас «$current»). '
                    'Если она не умеет работать с приложением, вернуть контроллер можно будет только по USB.\n\n' : ''}'
          'Контроллер «${d.name}» получит ${img.project} ${img.version} (сборка ${img.buildStamp}) и перезагрузит основное ядро.\n\n'
          'Насосом всё это время управляет ULP. Если новая прошивка не запустится или не подключится к Wi-Fi '
          'за минуту, контроллер сам вернёт прежнюю.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, false),
            child: const Text('Отмена'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Обновить'),
          ),
        ],
      ),
    );
    if (ok != true) return;
    try {
      final msg = await d.updateFirmware(img, allowOther: other);
      if (mounted) {
        setState(() {
          _result = msg;
          _resultOk = true;
          _img = null;
        });
      }
    } catch (e) {
      if (mounted) {
        setState(() {
          _result = '$e';
          _resultOk = false;
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final info = d.info;
    final img = _img;
    final busy = d.otaStage != null;
    return SectionCard(
      title: 'Обновление прошивки',
      icon: Icons.system_update_alt,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (info != null) ...[
            KV('Сейчас', '${info.fw} (сборка ${info.buildStamp})'),
            KV('Слот', info.otaPartition.isEmpty ? '—' : info.otaPartition),
            if (info.otaPending)
              Text(
                'Новая прошивка ещё проверяет себя: если она не подключится к Wi-Fi, будет откат.',
                style: TextStyle(color: t.colorScheme.tertiary),
              ),
            if (info.otaRolledBack)
              Text(
                'Последнее обновление не прижилось: контроллер вернул прежнюю прошивку.',
                style: TextStyle(color: t.colorScheme.error),
              ),
            const SizedBox(height: 8),
          ],
          if (!busy) _onlineRow(t, info),
          if (busy) ...[
            Text(d.otaStage!, style: t.textTheme.titleSmall),
            const SizedBox(height: 6),
            LinearProgressIndicator(
              value: d.otaProgress < 1 ? d.otaProgress : null,
            ),
            if (d.otaProgress < 1)
              Text(
                '${(d.otaProgress * 100).toStringAsFixed(0)} %',
                style: t.textTheme.bodySmall,
              ),
          ] else ...[
            Wrap(
              spacing: 8,
              runSpacing: 8,
              crossAxisAlignment: WrapCrossAlignment.center,
              children: [
                OutlinedButton.icon(
                  onPressed: _pick,
                  icon: const Icon(Icons.folder_open),
                  label: const Text('Выбрать файл .bin'),
                ),
                if (img != null)
                  FilledButton.icon(
                    onPressed: d.canUpdateOverWifi ? _update : null,
                    icon: const Icon(Icons.wifi_tethering),
                    label: const Text('Обновить по Wi-Fi'),
                  ),
              ],
            ),
            const SizedBox(height: 6),
            if (img != null) ...[
              KV('Файл', '${img.fileName} · ${img.size ~/ 1024} КБ'),
              KV(
                'Версия в файле',
                '${img.version} (сборка ${img.buildStamp}, ${img.idf})',
                color: info != null && img.buildStamp == info.buildStamp
                    ? t.colorScheme.tertiary
                    : null,
              ),
              if (info != null && img.buildStamp == info.buildStamp)
                Text(
                  'Эта сборка уже стоит на контроллере.',
                  style: t.textTheme.bodySmall,
                ),
              if (!d.canUpdateOverWifi)
                Text(
                  'Нужна связь с контроллером по Wi-Fi. По кабелю прошивайте задачей «Прошить контроллер» в VS Code.',
                  style: t.textTheme.bodySmall?.copyWith(
                    color: t.colorScheme.tertiary,
                  ),
                ),
            ],
            if (_fileError != null)
              Text(_fileError!, style: TextStyle(color: t.colorScheme.error)),
            if (_result != null)
              Padding(
                padding: const EdgeInsets.only(top: 6),
                child: Text(
                  _result!,
                  style: TextStyle(
                    color: _resultOk
                        ? const Color(0xFF2ECC71)
                        : t.colorScheme.error,
                  ),
                ),
              ),
            const SizedBox(height: 6),
            Text(
              'Файл: lolin s2 mini/pump_controller/build/pump_controller.bin (после сборки «idf.py build»).',
              style: t.textTheme.bodySmall,
            ),
          ],
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ OLED screen

class _DisplayCard extends StatefulWidget {
  const _DisplayCard({
    required this.device,
    required this.run,
    this.preview = true,
    this.settings = true,
  });

  final PumpDevice device;
  final bool preview; // live picture
  final bool settings; // what to show, power saving, brightness
  final Future<void> Function(Future<void> Function(), [String?]) run;

  @override
  State<_DisplayCard> createState() => _DisplayCardState();
}

const zapWake = {'channel', 'shed'};

/// Screen items this controller's program offers, in its drawing order.
List<(String, String, String)> _itemsFor(PumpDevice d) {
  final ids = d.display?.allItems ?? const [];
  if (ids.isEmpty) {
    return displayItems
        .where((x) => x.$1 != 'power' && x.$1 != 'channels')
        .toList();
  }
  return [
    for (final id in ids)
      displayItems.where((x) => x.$1 == id).firstOrNull ?? (id, id, ''),
  ];
}

class _DisplayCardState extends State<_DisplayCard> {
  Timer? _poll;
  Set<String> _items = {};
  Set<String> _wake = {};
  final _timeout = TextEditingController();
  double _contrast = 207;
  final _pageS = TextEditingController();
  final _dimS = TextEditingController();
  double _dimLevel = 8;
  bool _wakeOnChange = true;
  bool _extra = false; // rapture: page time, dimming, wake on change
  int _logLines = 2;
  bool _loaded = false;
  bool _dirty = false;

  PumpDevice get d => widget.device;

  @override
  void initState() {
    super.initState();
    _load();
    var n = 0;
    if (!widget.preview) return;
    _poll = Timer.periodic(const Duration(seconds: 1), (_) {
      // through the internet every 5 s: the broker's free traffic is limited
      if (d.online && (!d.viaCloud || n++ % 5 == 0)) d.refreshScreen();
    });
  }

  @override
  void dispose() {
    _poll?.cancel();
    super.dispose();
  }

  Future<void> _load() async {
    try {
      await d.refreshDisplay();
    } catch (_) {
      // offline: fall back to what we loaded before
    }
    final c = d.display;
    if (c == null || !mounted) return;
    setState(() => _fill(c));
  }

  DisplayConfig? _shown;

  void _fill(DisplayConfig c) {
    _shown = c;
    {
      _items = c.items.toSet();
      _wake = c.wake.toSet();
      _timeout.text = '${c.timeoutS}';
      _contrast = c.contrast.toDouble();
      _extra = c.pageS != null;
      _pageS.text = '${c.pageS ?? 4}';
      _dimS.text = '${c.dimS ?? 0}';
      _dimLevel = (c.dimLevel ?? 8).toDouble();
      _wakeOnChange = c.wakeOnChange ?? true;
      _logLines = c.logLines.clamp(1, 4);
      _loaded = true;
      _dirty = false;
    }
  }

  DisplayConfig _current() => DisplayConfig(
    items: [
      for (final it in displayItems)
        if (_items.contains(it.$1)) it.$1,
    ],
    timeoutS: int.tryParse(_timeout.text.trim()) ?? 0,
    contrast: _contrast.round(),
    pageS: _extra ? (int.tryParse(_pageS.text.trim()) ?? 4) : null,
    dimS: _extra ? (int.tryParse(_dimS.text.trim()) ?? 0) : null,
    dimLevel: _extra ? _dimLevel.round() : null,
    wakeOnChange: _extra ? _wakeOnChange : null,
    logLines: _logLines,
    wake: [
      for (final w in wakeEvents)
        if (_wake.contains(w.$1)) w.$1,
    ],
  );

  void _changed(VoidCallback f) => setState(() {
    f();
    _dirty = true;
  });

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final frame = d.screen;
    // changed elsewhere (another app): show it, unless you are editing here
    final now = d.display;
    if (_loaded && !_dirty && now != null && !identical(now, _shown)) {
      _fill(now);
    }
    final wake = OutlinedButton.icon(
      onPressed: d.online ? () => widget.run(d.wakeScreen) : null,
      icon: const Icon(Icons.light_mode),
      label: const Text('Разбудить экран'),
    );
    return SectionCard(
      title: widget.settings ? 'Настройки экрана' : 'Экран контроллера',
      icon: Icons.monitor,
      trailing: widget.settings
          ? IconButton(
              tooltip: 'Загрузить с контроллера',
              icon: const Icon(Icons.download),
              onPressed: _load,
            )
          : null,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          // live preview
          if (widget.preview)
            Center(
              child: Column(
                children: [
                  Container(
                    padding: const EdgeInsets.all(6),
                    decoration: BoxDecoration(
                      color: const Color(0xFF1B2433),
                      borderRadius: BorderRadius.circular(8),
                    ),
                    // scales down on a phone, at most 3x the 128x64 panel
                    child: ConstrainedBox(
                      constraints: const BoxConstraints(maxWidth: 128 * 3),
                      child: AspectRatio(
                        aspectRatio: 2,
                        child: frame == null
                            ? const Center(child: CircularProgressIndicator())
                            : CustomPaint(painter: _OledPainter(frame)),
                      ),
                    ),
                  ),
                  const SizedBox(height: 4),
                  Text(
                    frame == null
                        ? 'загрузка изображения…'
                        : '${frame.on ? 'экран включён' : 'экран погашен (показано, что будет при включении)'}'
                              '${frame.pages > 1 ? ' · страница ${frame.page} из ${frame.pages}' : ''}',
                    style: t.textTheme.bodySmall,
                  ),
                ],
              ),
            ),
          if (widget.preview && !widget.settings) ...[
            const SizedBox(height: 8),
            Center(child: wake),
          ],
          if (widget.preview && widget.settings) const SizedBox(height: 12),
          if (!widget.settings)
            const SizedBox.shrink()
          else if (!_loaded)
            const LinearProgressIndicator()
          else ...[
            Text(
              'Что показывать (по порядку сверху вниз; больше 8 строк — страницы листаются сами)',
              style: t.textTheme.titleSmall,
            ),
            for (final it in _itemsFor(d))
              CheckboxListTile(
                dense: true,
                contentPadding: EdgeInsets.zero,
                value: _items.contains(it.$1),
                title: Text(it.$2),
                subtitle: it.$3.isEmpty ? null : Text(it.$3),
                onChanged: (v) => _changed(
                  () => v == true ? _items.add(it.$1) : _items.remove(it.$1),
                ),
              ),
            if (_items.contains('logs'))
              Row(
                children: [
                  const Text('Строк лога: '),
                  DropdownButton<int>(
                    value: _logLines,
                    items: [
                      for (var i = 1; i <= 4; i++)
                        DropdownMenuItem(value: i, child: Text('$i')),
                    ],
                    onChanged: (v) => _changed(() => _logLines = v ?? 2),
                  ),
                ],
              ),
            const SizedBox(height: 12),
            Text('Энергосбережение', style: t.textTheme.titleSmall),
            const SizedBox(height: 6),
            TextField(
              controller: _timeout,
              keyboardType: TextInputType.number,
              onChanged: (_) => setState(() => _dirty = true),
              decoration: const InputDecoration(
                labelText: 'Гасить экран через',
                suffixText: 'с',
                helperText: '0 — экран всегда включён',
                isDense: true,
              ),
            ),
            if (_extra) ...[
              const SizedBox(height: 8),
              TextField(
                controller: _pageS,
                keyboardType: TextInputType.number,
                onChanged: (_) => setState(() => _dirty = true),
                decoration: const InputDecoration(
                  labelText: 'Листать страницы каждые',
                  suffixText: 'с',
                  helperText: 'когда строк больше 8',
                  isDense: true,
                ),
              ),
              const SizedBox(height: 8),
              TextField(
                controller: _dimS,
                keyboardType: TextInputType.number,
                onChanged: (_) => setState(() => _dirty = true),
                decoration: const InputDecoration(
                  labelText: 'Приглушать через',
                  suffixText: 'с',
                  helperText: '0 — не приглушать; потом гаснет по таймеру выше',
                  isDense: true,
                ),
              ),
              Row(
                children: [
                  const Text('Приглушённая яркость'),
                  Expanded(
                    child: Slider(
                      value: _dimLevel,
                      min: 0,
                      max: 255,
                      divisions: 51,
                      label: '${(_dimLevel / 255 * 100).round()} %',
                      onChanged: (v) => _changed(() => _dimLevel = v),
                    ),
                  ),
                ],
              ),
              SwitchListTile(
                dense: true,
                contentPadding: EdgeInsets.zero,
                title: const Text(
                  'Будить экран, когда меняется показанный сигнал',
                ),
                value: _wakeOnChange,
                onChanged: (v) => _changed(() => _wakeOnChange = v),
              ),
            ],
            const SizedBox(height: 8),
            Text('Будить экран, когда:', style: t.textTheme.bodyMedium),
            for (final w in wakeEvents.where(
              (w) => d.isRapture
                  ? false
                  : d.isZap
                  ? zapWake.contains(w.$1)
                  : !zapWake.contains(w.$1),
            ))
              CheckboxListTile(
                dense: true,
                contentPadding: EdgeInsets.zero,
                value: _wake.contains(w.$1),
                title: Text(w.$2),
                onChanged: (v) => _changed(
                  () => v == true ? _wake.add(w.$1) : _wake.remove(w.$1),
                ),
              ),
            Row(
              children: [
                const Text('Яркость'),
                Expanded(
                  child: Slider(
                    value: _contrast,
                    min: 0,
                    max: 255,
                    divisions: 51,
                    label: '${(_contrast / 255 * 100).round()} %',
                    onChanged: (v) => _changed(() => _contrast = v),
                  ),
                ),
              ],
            ),
            Wrap(
              spacing: 8,
              runSpacing: 8,
              children: [
                FilledButton.icon(
                  onPressed: d.online && _dirty
                      ? () => widget.run(() async {
                          await d.saveDisplay(_current());
                          if (mounted) setState(() => _dirty = false);
                        }, 'Экран настроен')
                      : null,
                  icon: const Icon(Icons.save),
                  label: const Text('Сохранить'),
                ),
                wake,
              ],
            ),
            const SizedBox(height: 6),
            Text(
              'Шрифт экрана без кириллицы: подписи латиницей, русское название контроллера выводится транслитом. '
              'Время приходит из интернета или из приложения при подключении (часовой пояс — как на этом устройстве).',
              style: t.textTheme.bodySmall,
            ),
          ],
        ],
      ),
    );
  }
}

/// Draws the 128x64 OLED picture, 3x scaled, with the panel's two-colour layout look.
class _OledPainter extends CustomPainter {
  _OledPainter(this.frame);

  final ScreenFrame frame;

  @override
  void paint(Canvas canvas, Size size) {
    final px = size.width / 128;
    final on = Paint()
      ..color = frame.on ? const Color(0xFF7FE3FF) : const Color(0xFF3A5560);
    for (var y = 0; y < 64; y++) {
      for (var x = 0; x < 128; x++) {
        if (frame.pixel(x, y)) {
          canvas.drawRect(
            Rect.fromLTWH(x * px, y * px, px * 0.9, px * 0.9),
            on,
          );
        }
      }
    }
  }

  @override
  bool shouldRepaint(_OledPainter old) => !identical(old.frame, frame);
}
