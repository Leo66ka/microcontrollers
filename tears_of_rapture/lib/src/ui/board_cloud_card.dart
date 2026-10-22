import 'package:flutter/material.dart';

import '../app_services.dart';
import '../device.dart';
import '../link/link.dart';
import 'widgets.dart';

/// Broker login stored in the controller (set_cloud), next to its Wi-Fi.
/// The controller never sends the password back.
class BoardCloudCard extends StatefulWidget {
  const BoardCloudCard({super.key, required this.device});

  final PumpDevice device;

  @override
  State<BoardCloudCard> createState() => _BoardCloudCardState();
}

class _BoardCloudCardState extends State<BoardCloudCard> {
  PumpDevice get d => widget.device;
  final _host = TextEditingController();
  final _port = TextEditingController(text: '8883');
  final _user = TextEditingController();
  final _pass = TextEditingController();
  bool _showPass = false;
  bool _edit = false;
  bool _busy = false;
  String? _msg;

  @override
  void dispose() {
    _host.dispose();
    _port.dispose();
    _user.dispose();
    _pass.dispose();
    super.dispose();
  }

  void _startEdit(Map? c) {
    _host.text = '${c?['host'] ?? ''}';
    _port.text = '${c?['port'] ?? 8883}';
    _user.text = '${c?['user'] ?? ''}';
    _pass.clear();
    setState(() {
      _edit = true;
      _msg = null;
    });
  }

  void _fromApp() {
    final c = AppServices.registry?.cloud?.config;
    if (c == null || !c.isSet) return;
    _host.text = c.host;
    _port.text = '${c.port}';
    _user.text = c.user;
    _pass.text = c.pass;
    setState(() {});
  }

  Future<void> _send(Map<String, dynamic> args, String done) async {
    setState(() {
      _busy = true;
      _msg = null;
    });
    try {
      await d.command('set_cloud', args: args);
      await d.refreshInfo(quiet: true);
      if (!mounted) return;
      setState(() {
        _edit = false;
        _msg = done;
      });
    } catch (e) {
      if (mounted) setState(() => _msg = 'Ошибка: $e');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _save() => _send({
    'host': _host.text.trim(),
    'port': int.tryParse(_port.text.trim()) ?? 8883,
    'user': _user.text.trim(),
    // empty = keep the password already in the controller
    if (_pass.text.isNotEmpty) 'pass': _pass.text,
  }, 'Сохранено, контроллер подключается к облаку');

  Future<void> _off() =>
      _send({'host': ''}, 'Облако на контроллере выключено');

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final c = d.info?.cloud;
    final enabled = c?['enabled'] == true;
    final connected = c?['connected'] == true;
    final err = '${c?['error'] ?? ''}';
    final canEdit = d.online && !_busy;
    final viaCloud = d.link?.kind == LinkKind.cloud;
    final appCfg = AppServices.registry?.cloud?.config;

    return SectionCard(
      title: 'Облако (EMQX)',
      icon: Icons.cloud,
      child: c == null
          ? Text(
              d.info == null
                  ? '…'
                  : 'На контроллере прошивка без облака: обновите её до rapture.',
              style: t.textTheme.bodySmall,
            )
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    Icon(
                      connected
                          ? Icons.cloud_done
                          : enabled
                          ? Icons.cloud_sync
                          : Icons.cloud_off,
                      size: 18,
                      color: connected
                          ? const Color(0xFF2ECC71)
                          : t.colorScheme.outline,
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Text(
                        !enabled
                            ? 'Не настроено'
                            : connected
                            ? 'Подключён к ${c['host']} как ${c['user']}'
                            : err.isNotEmpty
                            ? err
                            : 'Подключается к ${c['host']}…',
                      ),
                    ),
                  ],
                ),
                if (enabled && !connected && d.info?.wifi.connected != true)
                  Padding(
                    padding: const EdgeInsets.only(left: 26, top: 2),
                    child: Text(
                      'Нужен Wi-Fi с интернетом',
                      style: t.textTheme.bodySmall,
                    ),
                  ),
                const SizedBox(height: 12),
                if (_edit) ...[
                  TextField(
                    controller: _host,
                    decoration: const InputDecoration(
                      labelText: 'Адрес брокера',
                      hintText: 'xxxx.ala.eu-central-1.emqxsl.com',
                    ),
                  ),
                  TextField(
                    controller: _port,
                    keyboardType: TextInputType.number,
                    decoration: const InputDecoration(labelText: 'Порт (TLS)'),
                  ),
                  TextField(
                    controller: _user,
                    decoration: const InputDecoration(labelText: 'Логин'),
                  ),
                  TextField(
                    controller: _pass,
                    obscureText: !_showPass,
                    decoration: InputDecoration(
                      labelText: 'Пароль',
                      helperText: c['has_pass'] == true
                          ? 'Пусто = оставить пароль, который уже в контроллере'
                          : null,
                      suffixIcon: IconButton(
                        icon: Icon(
                          _showPass ? Icons.visibility_off : Icons.visibility,
                        ),
                        onPressed: () => setState(() => _showPass = !_showPass),
                      ),
                    ),
                  ),
                  if (viaCloud)
                    Padding(
                      padding: const EdgeInsets.only(top: 8),
                      child: Text(
                        'Сейчас связь только через облако: с неверными данными '
                        'контроллер пропадёт, пока его не настроят по USB или Wi-Fi.',
                        style: t.textTheme.bodySmall?.copyWith(
                          color: t.colorScheme.tertiary,
                        ),
                      ),
                    ),
                  const SizedBox(height: 12),
                ],
                Wrap(
                  spacing: 8,
                  runSpacing: 8,
                  children: [
                    if (!_edit)
                      FilledButton.tonalIcon(
                        onPressed: canEdit ? () => _startEdit(c) : null,
                        icon: const Icon(Icons.edit),
                        label: Text(enabled ? 'Изменить' : 'Настроить'),
                      )
                    else ...[
                      FilledButton.icon(
                        onPressed: canEdit && _host.text.trim().isNotEmpty
                            ? _save
                            : null,
                        icon: const Icon(Icons.save),
                        label: const Text('Сохранить в контроллер'),
                      ),
                      if (appCfg != null && appCfg.isSet)
                        TextButton(
                          onPressed: _fromApp,
                          child: const Text('Как в приложении'),
                        ),
                      TextButton(
                        onPressed: () => setState(() => _edit = false),
                        child: const Text('Отмена'),
                      ),
                    ],
                    if (enabled && !_edit)
                      TextButton(
                        onPressed: canEdit ? _off : null,
                        child: const Text('Выключить'),
                      ),
                  ],
                ),
                if (_msg != null)
                  Padding(
                    padding: const EdgeInsets.only(top: 8),
                    child: Text(_msg!, style: t.textTheme.bodySmall),
                  ),
              ],
            ),
    );
  }
}
