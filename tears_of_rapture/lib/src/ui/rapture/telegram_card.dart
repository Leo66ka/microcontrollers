import 'dart:async';

import 'package:flutter/material.dart';

import '../../device.dart';
import '../widgets.dart';
import '../zap_view.dart' show RunJob;

/// Telegram bot that lives in the controller: it answers a device name with
/// that device's screen (this board or any controller on the LAN).
class TelegramCard extends StatefulWidget {
  const TelegramCard({super.key, required this.device, required this.run});

  final PumpDevice device;
  final RunJob run;

  @override
  State<TelegramCard> createState() => _TelegramCardState();
}

class _TelegramCardState extends State<TelegramCard> {
  PumpDevice get d => widget.device;
  Map<String, dynamic>? _st;
  final _token = TextEditingController();
  Timer? _poll;

  @override
  void initState() {
    super.initState();
    _refresh();
    _poll = Timer.periodic(const Duration(seconds: 5), (_) => _refresh());
  }

  @override
  void dispose() {
    _poll?.cancel();
    _token.dispose();
    super.dispose();
  }

  Future<void> _refresh() async {
    final l = d.link;
    if (l == null || !mounted) return;
    try {
      final r = await l.request('get_telegram');
      if (mounted && r is Map) setState(() => _st = r.cast<String, dynamic>());
    } catch (_) {}
  }

  Future<void> _set(String token) => widget.run(() async {
    final r = await d.command('set_telegram', args: {'token': token});
    _token.clear();
    if (mounted && r is Map) setState(() => _st = r.cast<String, dynamic>());
  }, token.isEmpty ? 'Бот выключен' : 'Токен сохранён в контроллере');

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final st = _st;
    final enabled = st?['enabled'] == true;
    final bot = '${st?['bot'] ?? ''}';
    final err = '${st?['error'] ?? ''}';
    final online = st?['online'] == true;
    return SectionCard(
      title: 'Telegram-бот',
      icon: Icons.send,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (st == null)
            const LinearProgressIndicator()
          else if (!enabled)
            Text('Выключен: токен не задан.', style: t.textTheme.bodySmall)
          else
            Row(
              children: [
                Icon(
                  err.isNotEmpty
                      ? Icons.error_outline
                      : (online ? Icons.check_circle : Icons.hourglass_top),
                  size: 18,
                  color: err.isNotEmpty
                      ? t.colorScheme.error
                      : (online ? const Color(0xFF2ECC71) : null),
                ),
                const SizedBox(width: 6),
                Expanded(
                  child: Text(
                    err.isNotEmpty
                        ? err
                        : bot.isEmpty
                        ? 'подключаюсь к Telegram…'
                        : st['leader'] == true
                        ? '@$bot · опрашивает Telegram за все контроллеры · ответов: ${st['answered'] ?? 0}'
                        : '@$bot · в резерве: опрашивает «${st['leader_name'] ?? '?'}»'
                              '${online ? '' : ' (ждёт сеть)'}',
                    style: t.textTheme.bodyMedium?.copyWith(
                      color: err.isNotEmpty ? t.colorScheme.error : null,
                    ),
                  ),
                ),
              ],
            ),
          const SizedBox(height: 8),
          TextField(
            controller: _token,
            obscureText: true,
            autocorrect: false,
            enableSuggestions: false,
            decoration: InputDecoration(
              labelText: enabled
                  ? 'Новый токен (заменит текущий)'
                  : 'Токен бота',
              hintText: '123456789:AA…',
              isDense: true,
            ),
          ),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            children: [
              FilledButton.icon(
                onPressed: d.online ? () => _set(_token.text.trim()) : null,
                icon: const Icon(Icons.save),
                label: const Text('Сохранить'),
              ),
              if (enabled)
                TextButton(
                  onPressed: d.online ? () => _set('') : null,
                  child: const Text('Выключить бота'),
                ),
            ],
          ),
          const SizedBox(height: 6),
          Text(
            'Токен: @BotFather → /newbot. Хранится только в контроллере. Ставьте один и тот же '
            'токен на все контроллеры: опрашивает Telegram один из них, остальные в резерве и '
            'подхватят, если он пропадёт. Боту пишите имя в квадратных скобках: [Zap 61b550] — '
            'экран этого устройства, [все] — все, /start — список. Отвечает всем, кто найдёт бота.',
            style: t.textTheme.bodySmall,
          ),
        ],
      ),
    );
  }
}
