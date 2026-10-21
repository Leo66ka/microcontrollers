import 'dart:async';

import 'package:flutter/material.dart';

import '../device.dart';
import '../hw_models.dart';
import '../models.dart';
import 'widgets.dart';

/// Live Wi-Fi signal of the controller and its internet check, to find a good
/// place for it (and its antenna). Refreshes every second while switched on.
class SignalCard extends StatefulWidget {
  const SignalCard({super.key, required this.device});

  final PumpDevice device;

  @override
  State<SignalCard> createState() => _SignalCardState();
}

class _SignalCardState extends State<SignalCard> {
  Timer? _timer;
  bool _live = true;
  bool _busy = false;
  NetLive? _n;
  String? _error;
  bool _unsupported = false;

  @override
  void initState() {
    super.initState();
    _setLive(true);
  }

  @override
  void dispose() {
    _timer?.cancel();
    super.dispose();
  }

  void _setLive(bool on) {
    _timer?.cancel();
    _timer = null;
    setState(() => _live = on);
    if (on) {
      _tick();
      _timer = Timer.periodic(const Duration(seconds: 1), (_) => _tick());
    }
  }

  Future<void> _tick() async {
    if (_busy || !mounted) return;
    _busy = true;
    try {
      final n = await widget.device.netLive();
      if (!mounted) return;
      setState(() {
        _n = n;
        _error = null;
      });
    } catch (e) {
      if (!mounted) return;
      final s = e.toString();
      setState(() {
        if (s.contains('unknown')) {
          _unsupported = true;
          _timer?.cancel();
        }
        _error = s;
      });
    } finally {
      _busy = false;
    }
  }

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context);
    final n = _n;
    return SectionCard(
      title: 'Сигнал Wi-Fi и интернет',
      icon: Icons.network_check,
      trailing: _unsupported
          ? null
          : Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                if (_live)
                  Padding(
                    padding: const EdgeInsets.only(right: 4),
                    child: Icon(
                      Icons.fiber_manual_record,
                      size: 12,
                      color: t.colorScheme.error,
                    ),
                  ),
                Text('эфир', style: t.textTheme.labelMedium),
                Switch(value: _live, onChanged: _setLive),
              ],
            ),
      child: _unsupported
          ? const Text(
              'Прошивка контроллера пока не умеет это показывать: обновите её.',
            )
          : n == null
          ? (_error != null
                ? Text(_error!, style: TextStyle(color: t.colorScheme.error))
                : const LinearProgressIndicator())
          : _body(context, n),
    );
  }

  Widget _body(BuildContext context, NetLive n) {
    final t = Theme.of(context);
    if (!n.connected) {
      return Text(
        n.apActive
            ? 'Контроллер не подключён к Wi-Fi роутеру (своя точка доступа включена).'
            : 'Контроллер не подключён к Wi-Fi${n.ssid.isNotEmpty ? ' (пробует «${n.ssid}»)' : ''}.',
        style: TextStyle(color: t.colorScheme.error),
      );
    }
    final w = signalWords(n.rssi);
    final color = _barColor(w.bars);
    final q = (n.quality ?? 0).clamp(0, 100);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          crossAxisAlignment: CrossAxisAlignment.end,
          children: [
            _Bars(bars: w.bars, color: color),
            const SizedBox(width: 12),
            Text(
              '${n.rssi} дБм',
              style: t.textTheme.headlineMedium?.copyWith(color: color),
            ),
            const SizedBox(width: 12),
            Expanded(
              child: Text('$q % · ${w.label}', style: t.textTheme.titleSmall),
            ),
          ],
        ),
        const SizedBox(height: 8),
        ClipRRect(
          borderRadius: BorderRadius.circular(4),
          child: LinearProgressIndicator(
            value: q / 100,
            minHeight: 8,
            color: color,
          ),
        ),
        const SizedBox(height: 12),
        SizedBox(
          height: 90,
          width: double.infinity,
          child: CustomPaint(
            painter: _HistoryPainter(
              n.history,
              line: t.colorScheme.primary,
              grid: t.colorScheme.outlineVariant,
              text: t.colorScheme.onSurfaceVariant,
            ),
          ),
        ),
        Text(
          'последние ${(n.history.length * n.sampleMs / 1000).round()} с'
          '${n.rssiMin != null ? ' · мин ${n.rssiMin} · средн ${n.rssiAvg} · макс ${n.rssiMax} дБм' : ''}',
          style: t.textTheme.bodySmall,
        ),
        const SizedBox(height: 4),
        Text(
          '«${n.ssid}» · канал ${n.channel ?? '?'} · ${n.phy ?? ''} · точка ${n.bssid ?? '?'}\n'
          'IP ${n.ip}${n.gatewayIp != null ? ' · роутер ${n.gatewayIp}' : ''}',
          style: t.textTheme.bodySmall,
        ),
        const Divider(height: 24),
        _internet(context, n.internet),
        const SizedBox(height: 8),
        Text(
          'Как расположить: держите выше −67 дБм (3–4 деления). Ниже −75 дБм '
          'возможны обрывы. Металл, бетон и вода сильно глушат сигнал; '
          'поворачивайте плату антенной (верхний край) к роутеру.',
          style: t.textTheme.bodySmall?.copyWith(
            color: t.colorScheme.onSurfaceVariant,
          ),
        ),
      ],
    );
  }

  Widget _internet(BuildContext context, InternetCheck c) {
    final t = Theme.of(context);
    const green = Color(0xFF2ECC71);
    Widget step(String label, bool ok) => Chip(
      avatar: Icon(
        ok ? Icons.check_circle : Icons.cancel,
        size: 18,
        color: ok ? green : t.colorScheme.error,
      ),
      label: Text(label),
      visualDensity: VisualDensity.compact,
    );
    if (!c.checked) {
      return const Row(
        children: [
          SizedBox(
            width: 16,
            height: 16,
            child: CircularProgressIndicator(strokeWidth: 2),
          ),
          SizedBox(width: 8),
          Text('Проверяю интернет…'),
        ],
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Icon(
              c.ok ? Icons.public : Icons.public_off,
              color: c.ok ? green : t.colorScheme.error,
            ),
            const SizedBox(width: 8),
            Expanded(
              child: Text(
                c.ok
                    ? 'Интернет есть · отклик ${c.latencyMs} мс'
                    : 'Нет интернета${c.downS > 0 ? ' уже ${fmtDuration(c.downS * 1000)}' : ''}',
                style: t.textTheme.titleSmall?.copyWith(
                  color: c.ok ? null : t.colorScheme.error,
                ),
              ),
            ),
          ],
        ),
        const SizedBox(height: 6),
        Wrap(
          spacing: 6,
          runSpacing: 6,
          children: [
            step('Роутер', c.gateway),
            step('DNS', c.dns),
            step('Интернет', c.ok),
          ],
        ),
        const SizedBox(height: 4),
        Text(
          'проверено ${c.checkedAgoS} с назад · проверок ${c.checks}, неудачных ${c.fails}'
          '${!c.ok && c.gateway ? '\nРоутер отвечает, но выхода в интернет нет: проблема у роутера или провайдера.' : ''}'
          '${!c.gateway && !c.ok ? '\nРоутер не отвечает: слабый сигнал или роутер завис.' : ''}',
          style: t.textTheme.bodySmall,
        ),
      ],
    );
  }

  static Color _barColor(int bars) => switch (bars) {
    4 => const Color(0xFF2ECC71),
    3 => const Color(0xFF8BC34A),
    2 => const Color(0xFFFFB300),
    _ => const Color(0xFFE53935),
  };
}

class _Bars extends StatelessWidget {
  const _Bars({required this.bars, required this.color});

  final int bars;
  final Color color;

  @override
  Widget build(BuildContext context) {
    final off = Theme.of(context).colorScheme.outlineVariant;
    return Row(
      crossAxisAlignment: CrossAxisAlignment.end,
      children: [
        for (var i = 0; i < 4; i++)
          Container(
            width: 7,
            height: 10.0 + i * 8,
            margin: const EdgeInsets.only(right: 3),
            decoration: BoxDecoration(
              color: i < bars ? color : off,
              borderRadius: BorderRadius.circular(2),
            ),
          ),
      ],
    );
  }
}

/// RSSI history, −100…−30 dBm, with the −67 / −75 dBm guide lines.
class _HistoryPainter extends CustomPainter {
  _HistoryPainter(
    this.h, {
    required this.line,
    required this.grid,
    required this.text,
  });

  final List<int> h;
  final Color line, grid, text;

  static const top = -30.0, bottom = -100.0;

  double _y(double v, Size s) =>
      ((top - v) / (top - bottom)).clamp(0.0, 1.0) * s.height;

  @override
  void paint(Canvas canvas, Size s) {
    final gp = Paint()
      ..color = grid
      ..strokeWidth = 1;
    for (final g in const [-67.0, -75.0]) {
      final y = _y(g, s);
      canvas.drawLine(Offset(0, y), Offset(s.width, y), gp);
      final tp = TextPainter(
        text: TextSpan(
          text: '${g.toInt()}',
          style: TextStyle(fontSize: 9, color: text),
        ),
        textDirection: TextDirection.ltr,
      )..layout();
      tp.paint(canvas, Offset(s.width - tp.width - 2, y - tp.height));
    }
    if (h.length < 2) return;
    final p = Paint()
      ..color = line
      ..strokeWidth = 2
      ..style = PaintingStyle.stroke;
    final dx = s.width / (h.length - 1);
    Path? path;
    for (var i = 0; i < h.length; i++) {
      final v = h[i];
      if (v >= 0) {
        // not connected: break the line
        if (path != null) canvas.drawPath(path, p);
        path = null;
        continue;
      }
      final o = Offset(i * dx, _y(v.toDouble(), s));
      if (path == null) {
        path = Path()..moveTo(o.dx, o.dy);
      } else {
        path.lineTo(o.dx, o.dy);
      }
    }
    if (path != null) canvas.drawPath(path, p);
  }

  @override
  bool shouldRepaint(_HistoryPainter old) => old.h != h;
}
