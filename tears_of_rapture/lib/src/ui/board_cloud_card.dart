import 'package:flutter/material.dart';

import '../app_services.dart';
import '../device.dart';
import '../link/link.dart';
import 'widgets.dart';

/// Broker login stored in the controller (set_cloud), next to its Wi-Fi.
/// The fields show what the controller has; "Заполнить из приложения" copies
/// the app's login (entered once on the main screen). The app also sends it by
/// itself when the controller is reachable over USB or Wi-Fi.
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
  final _port = TextEditingController();
  final _user = TextEditingController();
  final _pass = TextEditingController();
  bool _dirty = false; // edited or filled from the app: keep the fields
  bool _showPass = false;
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

  /// What the controller has now (the password never comes back).
  void _showBoard(Map? board) {
    if (_dirty) return;
    void set(TextEditingController t, String v) {
      if (t.text != v) t.text = v;
    }

    set(_host, '${board?['host'] ?? ''}');
    set(_port, '${board?['port'] ?? 8883}');
    set(_user, '${board?['user'] ?? ''}');
    set(_pass, '');
  }

  void _fromApp() {
    final c = AppServices.registry?.cloud?.config;
    if (c == null || !c.isSet) return;
    _host.text = c.host;
    _port.text = '${c.port}';
    _user.text = c.user;
    _pass.text = c.pass;
    setState(() => _dirty = true);
  }

  Future<void> _send(
    Map<String, dynamic> args,
    String done, {
    required bool off,
  }) async {
    setState(() {
      _busy = true;
      _msg = null;
    });
    try {
      await d.command('set_cloud', args: args);
      final reg = AppServices.registry;
      await reg?.setCloudOffFor(d.id, off);
      final c = reg?.cloud?.config;
      if (!off &&
          c != null &&
          c.host == args['host'] &&
          c.user == args['user'] &&
          c.port == args['port'] &&
          c.pass == args['pass']) {
        await reg?.cloudSentTo(d.id);
      }
      await d.refreshInfo(quiet: true);
      if (!mounted) return;
      setState(() {
        _dirty = false;
        _msg = done;
      });
    } catch (e) {
      if (mounted) setState(() => _msg = 'Ошибка: $e');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _save() => _send(
    {
      'host': _host.text.trim(),
      'port': int.tryParse(_port.text.trim()) ?? 8883,
      'user': _user.text.trim(),
      // empty = keep the password already in the controller
      if (_pass.text.isNotEmpty) 'pass': _pass.text,
    },
    'Сохранено, контроллер подключается к облаку',
    off: false,
  );

  Future<void> _off() => _send(
    {'host': ''},
    'Облако на контроллере выключено. Приложение не будет включать его само, '
    'пока вы не нажмёте «Сохранить в контроллер».',
    off: true,
  );

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final c = d.info?.cloud;
    final enabled = c?['enabled'] == true;
    final connected = c?['connected'] == true;
    final err = '${c?['error'] ?? ''}';
    final canEdit = d.online && !_busy;
    final viaCloud = d.link?.kind == LinkKind.cloud;
    final appSet = AppServices.registry?.cloud?.config.isSet == true;
    final offByUser = AppServices.registry?.cloudOffFor(d.id) == true;
    _showBoard(c);

    void edited(String _) {
      if (!_dirty) setState(() => _dirty = true);
    }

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
                            ? (offByUser ? 'Выключено вами' : 'Не настроено')
                            : connected
                            ? 'Подключён к облаку'
                            : err.isNotEmpty
                            ? err
                            : 'Подключается…',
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
                Padding(
                  padding: const EdgeInsets.only(top: 8),
                  child: Text(
                    appSet
                        ? 'Контроллер сам получает данные облака из приложения, '
                              'когда оно видит его по USB или Wi-Fi.'
                        : 'Данные облака вводятся один раз на главном экране (значок '
                              'облака), оттуда их возьмёт контроллер.',
                    style: t.textTheme.bodySmall,
                  ),
                ),
                const SizedBox(height: 4),
                TextField(
                  controller: _host,
                  onChanged: edited,
                  decoration: const InputDecoration(labelText: 'Адрес брокера'),
                ),
                TextField(
                  controller: _port,
                  onChanged: edited,
                  keyboardType: TextInputType.number,
                  decoration: const InputDecoration(labelText: 'Порт (TLS)'),
                ),
                TextField(
                  controller: _user,
                  onChanged: edited,
                  decoration: const InputDecoration(labelText: 'Логин'),
                ),
                TextField(
                  controller: _pass,
                  onChanged: edited,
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
                      'контроллер пропадёт, пока его не увидят по USB или Wi-Fi.',
                      style: t.textTheme.bodySmall?.copyWith(
                        color: t.colorScheme.tertiary,
                      ),
                    ),
                  ),
                const SizedBox(height: 12),
                Wrap(
                  spacing: 8,
                  runSpacing: 8,
                  children: [
                    FilledButton.icon(
                      onPressed: canEdit && _host.text.trim().isNotEmpty
                          ? _save
                          : null,
                      icon: const Icon(Icons.save),
                      label: const Text('Сохранить в контроллер'),
                    ),
                    if (appSet)
                      OutlinedButton.icon(
                        onPressed: _fromApp,
                        icon: const Icon(Icons.auto_fix_high),
                        label: const Text('Заполнить из приложения'),
                      ),
                    if (_dirty)
                      TextButton(
                        onPressed: () => setState(() => _dirty = false),
                        child: const Text('Отмена'),
                      ),
                    if (enabled)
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
