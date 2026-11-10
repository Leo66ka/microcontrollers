/// Bluetooth LE link to a controller (ESP32-S3, C3, C6; the S2 has no
/// Bluetooth). The same JSON lines as over USB, see the firmware's ble.c:
/// requests are written to RX (split to the MTU), each reply comes back as
/// notifications on TX and ends with '\n'.
library;

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:universal_ble/universal_ble.dart';

import 'link.dart';

const torBleService = '3f6a0001-5d2b-4c7e-9a41-8e2f1b7c0d55';
const torBleRx = '3f6a0002-5d2b-4c7e-9a41-8e2f1b7c0d55';
const torBleTx = '3f6a0003-5d2b-4c7e-9a41-8e2f1b7c0d55';

/// Bluetooth is there on phones and computers (not on the web build).
bool get bleSupported =>
    !kIsWeb &&
    (Platform.isAndroid ||
        Platform.isIOS ||
        Platform.isMacOS ||
        Platform.isWindows ||
        Platform.isLinux);

class BleLink implements ControllerLink {
  BleLink._(this.deviceId, this._mtu);

  /// The platform's id of the peripheral (a MAC, or a UUID on Apple).
  final String deviceId;
  final int _mtu;
  bool _open = true;
  final _queue = SerialQueue();
  final _rx = <int>[];
  final _pending = <int, Completer<Map>>{};
  int _nextId = 1;
  StreamSubscription<Uint8List>? _valueSub;
  StreamSubscription<bool>? _connSub;
  final _closed = Completer<void>();

  /// Completes when the connection ends (either side).
  Future<void> get onClosed => _closed.future;

  /// Connects, finds the service, subscribes to replies.
  static Future<BleLink> connect(String deviceId) async {
    await UniversalBle.connect(deviceId, timeout: const Duration(seconds: 15));
    try {
      final services = await UniversalBle.discoverServices(deviceId);
      if (!services.any((s) => s.uuid.toLowerCase() == torBleService)) {
        throw LinkException('нет службы контроллера на этом устройстве');
      }
      var mtu = 23;
      try {
        mtu = await UniversalBle.requestMtu(deviceId, 517);
      } catch (_) {
        // the OS negotiates it by itself (Apple, Windows): 23 is the floor
      }
      final l = BleLink._(deviceId, mtu);
      l._valueSub = UniversalBle.characteristicValueStream(
        deviceId,
        torBleTx,
      ).listen(l._onBytes);
      l._connSub = UniversalBle.connectionStream(deviceId).listen((up) {
        if (!up) l._lost('Bluetooth: связь прервалась');
      });
      await UniversalBle.subscribeNotifications(
        deviceId,
        torBleService,
        torBleTx,
      );
      if (Platform.isAndroid) {
        try {
          await UniversalBle.requestConnectionPriority(
            deviceId,
            BleConnectionPriority.highPerformance,
          );
        } catch (_) {}
      }
      return l;
    } catch (e) {
      try {
        await UniversalBle.disconnect(deviceId);
      } catch (_) {}
      rethrow;
    }
  }

  @override
  LinkKind get kind => LinkKind.ble;

  @override
  String get address => deviceId;

  @override
  bool get isOpen => _open;

  void _onBytes(Uint8List bytes) {
    _rx.addAll(bytes);
    while (true) {
      final nl = _rx.indexOf(10);
      if (nl < 0) break;
      final line = utf8.decode(_rx.sublist(0, nl), allowMalformed: true);
      _rx.removeRange(0, nl + 1);
      try {
        final j = jsonDecode(line);
        if (j is Map) {
          final id = j['id'];
          final c = _pending.remove(id is num ? id.toInt() : -1);
          if (c != null && !c.isCompleted) c.complete(j);
        }
      } catch (_) {
        // a broken line (lost notification): its request will time out
      }
    }
    if (_rx.length > 256 * 1024) _rx.clear();
  }

  void _lost(String why) {
    if (!_open) return;
    _open = false;
    for (final c in _pending.values) {
      if (!c.isCompleted) c.completeError(LinkException(why));
    }
    _pending.clear();
    _valueSub?.cancel();
    _connSub?.cancel();
    if (!_closed.isCompleted) _closed.complete();
  }

  @override
  Future<dynamic> request(
    String cmd, {
    Map<String, dynamic> args = const {},
    Duration timeout = const Duration(seconds: 3),
  }) {
    if (!_open) throw LinkException('Bluetooth не подключён');
    return _queue.run(() async {
      if (!_open) throw LinkException('Bluetooth не подключён');
      final id = _nextId++;
      final done = Completer<Map>();
      _pending[id] = done;
      final bytes = utf8.encode(
        '${jsonEncode({...args, 'id': id, 'cmd': cmd})}\n',
      );
      final piece = (_mtu - 3).clamp(20, 512);
      try {
        for (var off = 0; off < bytes.length; off += piece) {
          final end = off + piece < bytes.length ? off + piece : bytes.length;
          await UniversalBle.write(
            deviceId,
            torBleService,
            torBleRx,
            Uint8List.fromList(bytes.sublist(off, end)),
          );
        }
        // a slower radio than Wi-Fi: a few seconds more for every command
        final r = await done.future.timeout(
          timeout + const Duration(seconds: 4),
          onTimeout: () => throw LinkException('нет ответа по Bluetooth'),
        );
        if (r['ok'] == true) return r['data'];
        throw ApiException('${r['error'] ?? 'error'}');
      } on LinkException {
        rethrow;
      } on ApiException {
        rethrow;
      } catch (e) {
        throw LinkException('Bluetooth: $e');
      } finally {
        _pending.remove(id);
      }
    });
  }

  @override
  Future<void> close() async {
    _lost('Bluetooth закрыт');
    try {
      await UniversalBle.disconnect(deviceId);
    } catch (_) {}
  }
}
