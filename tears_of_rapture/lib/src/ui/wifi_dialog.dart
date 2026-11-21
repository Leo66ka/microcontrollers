import 'package:flutter/material.dart';

import '../device.dart';
import '../mac_wifi.dart';
import '../link/link.dart';
import '../models.dart';
import 'widgets.dart';

/// Scan networks around the controller and save one of them on it
/// (works over USB, so a new controller can be put on Wi-Fi from the desk).
class WifiDialog extends StatefulWidget {
  const WifiDialog({super.key, required this.device, this.initialSsid});

  final PumpDevice device;
  final String? initialSsid;

  @override
  State<WifiDialog> createState() => _WifiDialogState();
}

class _WifiDialogState extends State<WifiDialog> {
  List<WifiNetwork>? _nets;
  String? _error;
  final _ssid = TextEditingController();
  final _pass = TextEditingController();
  bool _busy = false;
  bool _showPass = false;
  bool _connectNow = true;
  bool _secure = true;

  /// Networks saved on this Mac (macOS only).
  List<String> _macNets = [];
  bool _macBusy = false;
  bool _macAll = false;
  String? _macNote;

  @override
  void initState() {
    super.initState();
    _ssid.text = widget.initialSsid ?? '';
    _connectNow = !(widget.device.info?.wifi.connected ?? false);
    _scan();
    if (MacWifi.supported) {
      MacWifi.savedNetworks().then((n) {
        if (mounted) setState(() => _macNets = n);
      }, onError: (_) {});
    }
  }

  /// Takes the network name and its password from this Mac (macOS asks the user).
  Future<void> _fromMac(String ssid) async {
    setState(() {
      _ssid.text = ssid;
      _secure = true;
      _macBusy = true;
      _macNote =
          'macOS спросит пароль администратора (или Touch ID), чтобы показать пароль сети «$ssid»…';
    });
    try {
      final pass = await MacWifi.password(ssid);
      if (!mounted) return;
      setState(() {
        _pass.text = pass;
        _secure = pass.isNotEmpty;
        _macNote = 'Пароль взят из связки ключей Mac';
      });
    } catch (e) {
      if (mounted) {
        setState(() => _macNote = 'Не удалось: $e. Введите пароль вручную.');
      }
    } finally {
      if (mounted) setState(() => _macBusy = false);
    }
  }

  Future<void> _scan() async {
    setState(() {
      _nets = null;
      _error = null;
    });
    try {
      final n = await widget.device.scanWifi();
      if (mounted) setState(() => _nets = n);
    } catch (e) {
      if (mounted) setState(() => _error = '$e');
    }
  }

  void _select(WifiNetwork n) => setState(() {
    _ssid.text = n.ssid;
    _secure = n.secure;
    _pass.clear();
  });

  String? get _passError {
    final l = _pass.text.length;
    if (l == 0) return _secure ? 'для защищённой сети нужен пароль' : null;
    if (l < 8 || l > 63) return 'пароль Wi-Fi: от 8 до 63 символов';
    return null;
  }

  Future<void> _save() async {
    final ssid = _ssid.text.trim();
    if (ssid.isEmpty || _passError != null) {
      setState(() {});
      return;
    }
    setState(() => _busy = true);
    final viaWifi = widget.device.link?.kind == LinkKind.wifi;
    try {
      await widget.device.addWifi(ssid, _pass.text, connect: _connectNow);
      if (!mounted) return;
      Navigator.pop(context);
      showInfo(
        context,
        !_connectNow
            ? 'Сеть «$ssid» сохранена в контроллере'
            : viaWifi
            ? 'Контроллер переключается на «$ssid»: связь по Wi-Fi пропадёт на несколько секунд'
            : 'Контроллер подключается к «$ssid». Как только он получит адрес, приложение подключится и по Wi-Fi',
      );
    } catch (e) {
      if (mounted) {
        setState(() => _busy = false);
        showError(context, e);
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final w = widget.device.info?.wifi;
    final full =
        w != null &&
        w.saved.length >= w.maxSaved &&
        !w.saved.any((s) => s.ssid == _ssid.text.trim());
    return AlertDialog(
      title: Row(
        children: [
          const Expanded(child: Text('Добавить сеть Wi-Fi')),
          IconButton(
            tooltip: 'Искать снова',
            onPressed: _nets == null && _error == null ? null : _scan,
            icon: const Icon(Icons.refresh),
          ),
        ],
      ),
      content: SizedBox(
        width: 440,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Text(
                'Сети, которые видит контроллер:',
                style: t.textTheme.bodySmall,
              ),
              const SizedBox(height: 6),
              SizedBox(
                height: 220,
                child: _error != null
                    ? Center(child: Text('Не удалось: $_error'))
                    : _nets == null
                    ? const Center(child: CircularProgressIndicator())
                    : _nets!.isEmpty
                    ? const Center(child: Text('Сетей не найдено'))
                    : ListView(
                        children: [
                          for (final n in _nets!)
                            ListTile(
                              dense: true,
                              selected: n.ssid == _ssid.text,
                              leading: Icon(
                                n.rssi > -60
                                    ? Icons.network_wifi
                                    : n.rssi > -75
                                    ? Icons.network_wifi_3_bar
                                    : Icons.network_wifi_1_bar,
                              ),
                              title: Text(n.ssid),
                              subtitle: Text(
                                '${n.rssi} dBm${n.saved ? ' · уже сохранена' : ''}',
                              ),
                              trailing: n.secure
                                  ? const Icon(Icons.lock, size: 16)
                                  : null,
                              onTap: () => _select(n),
                            ),
                        ],
                      ),
              ),
              if (_macNets.isNotEmpty) ...[
                const SizedBox(height: 8),
                Text(
                  'Сети, сохранённые на этом Mac (пароль подставится сам):',
                  style: t.textTheme.bodySmall,
                ),
                const SizedBox(height: 4),
                Builder(
                  builder: (context) {
                    // networks the controller can see first; the rest on request
                    final seen = {
                      for (final n in _nets ?? const <WifiNetwork>[]) n.ssid,
                    };
                    final visible = _macNets.where(seen.contains).toList();
                    final others = _macNets
                        .where((n) => !seen.contains(n))
                        .toList();
                    final shown = [...visible, if (_macAll) ...others];
                    return Wrap(
                      spacing: 6,
                      runSpacing: 6,
                      children: [
                        for (final n in shown)
                          ActionChip(
                            avatar: Icon(
                              seen.contains(n) ? Icons.wifi : Icons.laptop_mac,
                              size: 16,
                            ),
                            label: Text(n),
                            tooltip: seen.contains(n)
                                ? 'контроллер видит эту сеть'
                                : 'контроллер сейчас эту сеть не видит',
                            onPressed: _macBusy ? null : () => _fromMac(n),
                          ),
                        if (others.isNotEmpty)
                          TextButton(
                            onPressed: () => setState(() => _macAll = !_macAll),
                            child: Text(
                              _macAll
                                  ? 'скрыть остальные'
                                  : 'ещё ${others.length}',
                            ),
                          ),
                      ],
                    );
                  },
                ),
                if (_macNote != null)
                  Padding(
                    padding: const EdgeInsets.only(top: 4),
                    child: Text(_macNote!, style: t.textTheme.bodySmall),
                  ),
              ],
              const SizedBox(height: 8),
              TextField(
                contextMenuBuilder: nativeTextMenu,
                controller: _ssid,
                decoration: const InputDecoration(labelText: 'Имя сети (SSID)'),
                onChanged: (_) => setState(() {}),
              ),
              TextField(
                contextMenuBuilder: nativeTextMenu,
                controller: _pass,
                obscureText: !_showPass,
                onChanged: (_) => setState(() {}),
                decoration: InputDecoration(
                  labelText: 'Пароль',
                  errorText: _pass.text.isEmpty ? null : _passError,
                  helperText: _secure ? null : 'открытая сеть: пароль не нужен',
                  suffixIcon: IconButton(
                    icon: Icon(
                      _showPass ? Icons.visibility_off : Icons.visibility,
                    ),
                    onPressed: () => setState(() => _showPass = !_showPass),
                  ),
                ),
                onSubmitted: (_) => _save(),
              ),
              CheckboxListTile(
                contentPadding: EdgeInsets.zero,
                value: _connectNow,
                onChanged: (v) => setState(() => _connectNow = v ?? true),
                title: const Text('Подключиться к ней сразу'),
                subtitle: const Text(
                  'иначе контроллер просто запомнит сеть и сам выберет самую сильную',
                ),
              ),
              if (full)
                Text(
                  'В контроллере уже ${w.maxSaved} сетей: удалите одну, чтобы добавить новую.',
                  style: TextStyle(color: t.colorScheme.error),
                ),
              Text(
                'Пароль хранится только в контроллере и обратно не передаётся.',
                style: t.textTheme.bodySmall,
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
          onPressed: _busy || full || _ssid.text.trim().isEmpty ? null : _save,
          child: Text(_connectNow ? 'Сохранить и подключить' : 'Сохранить'),
        ),
      ],
    );
  }
}
