import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../link/cloud_link.dart';
import '../registry.dart';
import 'widgets.dart';

/// Cloud icon for the app bar: green when the app is connected to the broker.
class CloudButton extends StatelessWidget {
  const CloudButton({super.key, required this.registry});

  final DeviceRegistry registry;

  @override
  Widget build(BuildContext context) {
    final hub = registry.cloud;
    final ok = hub?.connected == true;
    final set = hub?.config.isSet == true;
    return IconButton(
      tooltip: !set
          ? 'Интернет-доступ не настроен'
          : ok
          ? 'Облако подключено'
          : (hub?.error ?? 'Подключаюсь к облаку…'),
      icon: Icon(
        !set ? Icons.cloud_off : (ok ? Icons.cloud_done : Icons.cloud_sync),
        color: ok ? const Color(0xFF2ECC71) : null,
      ),
      onPressed: () => showDialog(
        context: context,
        builder: (_) => CloudDialog(registry: registry),
      ),
    );
  }
}

class CloudDialog extends StatefulWidget {
  const CloudDialog({super.key, required this.registry});

  final DeviceRegistry registry;

  @override
  State<CloudDialog> createState() => _CloudDialogState();
}

class _CloudDialogState extends State<CloudDialog> {
  late final CloudConfig _c =
      widget.registry.cloud?.config ?? CloudConfig.empty;
  late final _host = TextEditingController(text: _c.host);
  late final _port = TextEditingController(text: '${_c.port}');
  late final _user = TextEditingController(text: _c.user);
  late final _pass = TextEditingController(text: _c.pass);
  late final _bHost = TextEditingController(text: _c.backup?.host ?? '');
  late final _bPort = TextEditingController(text: '${_c.backup?.port ?? 8883}');
  late final _bUser = TextEditingController(text: _c.backup?.user ?? '');
  late final _bPass = TextEditingController(text: _c.backup?.pass ?? '');
  bool _showPass = false;
  late bool _edit = !_c.isSet;

  @override
  void dispose() {
    _host.dispose();
    _port.dispose();
    _user.dispose();
    _pass.dispose();
    _bHost.dispose();
    _bPort.dispose();
    _bUser.dispose();
    _bPass.dispose();
    super.dispose();
  }

  String? _saveError;

  Future<void> _save({bool off = false}) async {
    final err = await widget.registry.setCloudConfig(
      off
          ? null
          : CloudConfig(
              host: _host.text.trim(),
              port: int.tryParse(_port.text.trim()) ?? 8883,
              user: _user.text.trim(),
              pass: _pass.text,
              backup: _bHost.text.trim().isEmpty
                  ? null
                  : CloudConfig(
                      host: _bHost.text.trim(),
                      port: int.tryParse(_bPort.text.trim()) ?? 8883,
                      user: _bUser.text.trim(),
                      pass: _bPass.text,
                    ),
            ),
    );
    if (!mounted) return;
    if (err != null) {
      setState(() {
        _saveError = err;
        _edit = false;
      });
      return;
    }
    Navigator.pop(context);
  }

  /// «Вставить» next to a field: reads the clipboard itself (iOS asks once
  /// to allow it), for when the text menu offers no paste.
  Widget _paste(TextEditingController c) => IconButton(
    tooltip: 'Вставить',
    icon: const Icon(Icons.content_paste),
    onPressed: () async {
      final d = await Clipboard.getData(Clipboard.kTextPlain);
      final v = d?.text?.trim() ?? '';
      if (v.isEmpty) {
        if (mounted) showInfo(context, 'В буфере обмена нет текста');
        return;
      }
      setState(() => c.text = v);
    },
  );

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    return ListenableBuilder(
      listenable: widget.registry,
      builder: (context, _) {
        final hub = widget.registry.cloud;
        final online =
            hub?.presence.values.where((p) => p.online).toList() ?? [];
        return AlertDialog(
          title: const Text('Доступ через интернет'),
          content: SizedBox(
            width: 420,
            child: SingleChildScrollView(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                mainAxisSize: MainAxisSize.min,
                children: [
                  Text(
                    hub == null || !hub.config.isSet
                        ? 'Брокер не задан. Введите данные своего брокера EMQX: '
                              'адрес (Overview → Address), порт TLS 8883, логин и пароль '
                              '(Access Control → Authentication). Они хранятся в данных '
                              'приложения на этом устройстве и переживают пересборки.'
                        : hub.connected
                        ? 'Приложение подключено к облаку (${hub.via}).'
                        : (hub.error ?? 'Подключаюсь…'),
                  ),
                  if (_saveError != null)
                    Padding(
                      padding: const EdgeInsets.only(top: 8),
                      child: Text(
                        '$_saveError. Данные работают до закрытия приложения.',
                        style: t.textTheme.bodySmall?.copyWith(
                          color: t.colorScheme.error,
                        ),
                      ),
                    ),
                  const SizedBox(height: 8),
                  Text(
                    online.isEmpty
                        ? 'Контроллеров в облаке пока нет. Контроллер получит эти данные сам, '
                              'когда приложение увидит его по USB или Wi-Fi (нужны прошивка '
                              'rapture и Wi-Fi с интернетом).'
                        : 'В облаке: ${online.map((p) {
                            final n = p.name.isEmpty ? p.id : p.name;
                            final b = hub?.brokerOf(p.id);
                            return b == null ? n : '$n ($b)';
                          }).join(', ')}',
                    style: t.textTheme.bodySmall,
                  ),
                  const SizedBox(height: 12),
                  if (!_edit)
                    TextButton.icon(
                      icon: const Icon(Icons.edit),
                      label: const Text('Изменить брокер'),
                      onPressed: () => setState(() => _edit = true),
                    )
                  else ...[
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _host,
                      decoration: InputDecoration(
                        labelText: 'Адрес',
                        suffixIcon: _paste(_host),
                      ),
                    ),
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _port,
                      keyboardType: TextInputType.number,
                      decoration: const InputDecoration(
                        labelText: 'Порт (TLS)',
                      ),
                    ),
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _user,
                      decoration: InputDecoration(
                        labelText: 'Логин',
                        suffixIcon: _paste(_user),
                      ),
                    ),
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _pass,
                      obscureText: !_showPass,
                      decoration: InputDecoration(
                        labelText: 'Пароль',
                        suffixIcon: Row(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            _paste(_pass),
                            IconButton(
                              icon: Icon(
                                _showPass
                                    ? Icons.visibility_off
                                    : Icons.visibility,
                              ),
                              onPressed: () =>
                                  setState(() => _showPass = !_showPass),
                            ),
                          ],
                        ),
                      ),
                    ),
                    const SizedBox(height: 16),
                    Text(
                      'Запасной брокер (необязательно)',
                      style: t.textTheme.titleSmall,
                    ),
                    Text(
                      'Например HiveMQ Cloud. Пока основной не отвечает, контроллеры '
                      'работают через запасной; приложение подключено к обоим.',
                      style: t.textTheme.bodySmall,
                    ),
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _bHost,
                      decoration: InputDecoration(
                        labelText: 'Адрес (пусто = без запасного)',
                        suffixIcon: _paste(_bHost),
                      ),
                    ),
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _bPort,
                      keyboardType: TextInputType.number,
                      decoration: const InputDecoration(
                        labelText: 'Порт (TLS)',
                      ),
                    ),
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _bUser,
                      decoration: InputDecoration(
                        labelText: 'Логин',
                        suffixIcon: _paste(_bUser),
                      ),
                    ),
                    TextField(
                      contextMenuBuilder: nativeTextMenu,
                      controller: _bPass,
                      obscureText: !_showPass,
                      decoration: InputDecoration(
                        labelText: 'Пароль',
                        suffixIcon: _paste(_bPass),
                      ),
                    ),
                  ],
                ],
              ),
            ),
          ),
          actions: [
            if (_edit && _c.isSet)
              TextButton(
                onPressed: () => _save(off: true),
                child: const Text('Отключить'),
              ),
            TextButton(
              onPressed: () => Navigator.pop(context),
              child: const Text('Закрыть'),
            ),
            if (_edit)
              FilledButton(onPressed: _save, child: const Text('Сохранить')),
          ],
        );
      },
    );
  }
}
