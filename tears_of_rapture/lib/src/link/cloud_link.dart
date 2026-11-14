/// Remote access through the MQTT broker: works from anywhere with internet,
/// no VPN. One [CloudHub] connection per app; one [CloudLink] per controller.
///
/// Topics (see cloud.h in the firmware):
///   `tor/ID/req`     app -> controller, the same JSON commands as over Wi-Fi
///   `tor/ID/res`     controller -> app, replies matched by "id"
///   `tor/ID/status`  retained {"online": bool, "id", "name", ...}
library;

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math';

import 'package:flutter/foundation.dart';
import 'package:mqtt_client/mqtt_client.dart';
import 'package:mqtt_client/mqtt_server_client.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'link.dart';

/// Broker address and login, typed in once per app install (cloud icon on the
/// main screen). Kept in the app's own data on this device (survives rebuilds
/// and updates), never in the project, a build or a file you share.
class CloudConfig {
  const CloudConfig({
    required this.host,
    this.port = 8883,
    required this.user,
    required this.pass,
    this.backup,
  });

  static const empty = CloudConfig(host: '', user: '', pass: '');

  final String host;
  final int port;
  final String user;
  final String pass;

  /// Second broker (e.g. HiveMQ Cloud), used while the main one is down.
  final CloudConfig? backup;

  bool get isSet => host.isNotEmpty;
  bool get hasBackup => backup?.isSet == true;

  CloudConfig withBackup(CloudConfig? b) => CloudConfig(
    host: host,
    port: port,
    user: user,
    pass: pass,
    backup: b != null && b.isSet ? b : null,
  );

  Map<String, dynamic> toJson() => {
    'host': host,
    'port': port,
    'user': user,
    'pass': pass,
    if (hasBackup) 'backup': backup!.toJson(),
  };

  static CloudConfig _fromMap(Map j) => CloudConfig(
    host: '${j['host'] ?? ''}',
    port: (j['port'] as num?)?.toInt() ?? 8883,
    user: '${j['user'] ?? ''}',
    pass: '${j['pass'] ?? ''}',
    backup: j['backup'] is Map ? _fromMap(j['backup'] as Map) : null,
  );

  static const _key = 'cloud_config';

  static CloudConfig _parse(String raw) => _fromMap(jsonDecode(raw) as Map);

  static Future<CloudConfig> load() async {
    try {
      final prefs = await SharedPreferences.getInstance();
      final raw = prefs.getString(_key);
      if (raw != null) return _parse(raw);
      // earlier versions kept it in the keychain: move it over, one try only
      // (macOS asks for the login password; "Deny" must not ask again)
      if (prefs.getBool('cloud_keychain_checked') == true) return empty;
      await prefs.setBool('cloud_keychain_checked', true);
      const old = FlutterSecureStorage(
        mOptions: MacOsOptions(usesDataProtectionKeychain: false),
      );
      final legacy = await old.read(key: _key);
      if (legacy == null) return empty;
      await prefs.setString(_key, legacy);
      await old.delete(key: _key);
      return _parse(legacy);
    } catch (_) {
      return empty;
    }
  }

  /// null = forget (remote access off).
  static Future<void> save(CloudConfig? c) async {
    final prefs = await SharedPreferences.getInstance();
    if (c == null || !c.isSet) {
      await prefs.remove(_key);
      return;
    }
    await prefs.setString(_key, jsonEncode(c.toJson()));
  }
}

/// What a controller announces on `tor/ID/status`.
class CloudPresence {
  CloudPresence(this.id, Map j)
    : online = j['online'] == true,
      name = '${j['name'] ?? ''}',
      ip = '${j['ip'] ?? ''}',
      fw = '${j['fw'] ?? ''}';
  final String id;
  final bool online;
  final String name;
  final String ip;
  final String fw;
}

/// One connection to one broker (the main or the backup one).
class _Broker extends ChangeNotifier {
  _Broker(this.config, this.label, this.onPresence);

  CloudConfig config;
  final String label; // "основной" / "запасной"
  final void Function(CloudPresence p) onPresence;
  MqttServerClient? _client;
  bool connected = false;
  bool _useWs = false;

  /// How the app is connected: "TLS 8883" or "WebSocket 8084".
  String via = '';
  bool _connecting = false;
  bool _stopped = false;
  String? error;
  Timer? _retry;
  int _backoffS = 2;

  final _session = _randomTag();
  int _nextId = 1;
  final _pending = <String, Completer<dynamic>>{};

  /// Last presence of every controller seen on this broker.
  final presence = <String, CloudPresence>{};

  static String _randomTag() {
    final r = Random.secure();
    return List.generate(6, (_) => r.nextInt(36).toRadixString(36)).join();
  }

  void start() {
    _stopped = false;
    if (config.isSet) _connect();
  }

  Future<void> reconfigure(CloudConfig c) async {
    config = c;
    presence.clear();
    await _drop();
    _backoffS = 2;
    start();
  }

  Future<void> stop() async {
    _stopped = true;
    await _drop();
  }

  Future<void> _drop() async {
    _retry?.cancel();
    final c = _client;
    _client = null;
    connected = false;
    c?.disconnect();
    _failPending('нет связи с облаком');
    notifyListeners();
  }

  Future<void> _connect() async {
    if (_connecting || _stopped || !config.isSet) return;
    _connecting = true;
    // MQTT over TLS (8883); if that fails, secure WebSocket (EMQX 8084, flespi 443,
    // HiveMQ Cloud 8884): some mobile networks and routers block port 8883.
    final ws = _useWs;
    final c = ws
        ? MqttServerClient.withPort(
            'wss://${config.host}/mqtt',
            'app-$_session',
            _wsPort,
          )
        : MqttServerClient.withPort(config.host, 'app-$_session', config.port);
    if (ws) {
      c.useWebSocket = true;
      c.websocketProtocols = MqttClientConstants.protocolsSingleDefault;
    } else {
      c.secure = true;
    }
    c.keepAlivePeriod = 30;
    c.connectTimeoutPeriod = 10000;
    c.logging(on: false);
    c.setProtocolV311();
    c.onDisconnected = () {
      if (!identical(_client, c)) return;
      connected = false;
      _failPending('связь с облаком прервалась');
      notifyListeners();
      _scheduleRetry();
    };
    c.connectionMessage = MqttConnectMessage()
        .withClientIdentifier('app-$_session')
        .authenticateAs(config.user, config.pass)
        .startClean();
    _client = c;
    try {
      // A port that silently drops packets hangs the library's connect: own limit.
      await c.connect().timeout(
        const Duration(seconds: 15),
        onTimeout: () => throw const SocketException('нет ответа за 15 с'),
      );
      if (c.connectionStatus?.state != MqttConnectionState.connected) {
        throw Exception(c.connectionStatus?.returnCode?.name ?? 'отказ');
      }
      c.updates?.listen(_onMessages);
      c.subscribe('tor/+/status', MqttQos.atMostOnce);
      c.subscribe('tor/+/res', MqttQos.atMostOnce);
      connected = true;
      error = null;
      via = ws ? 'WebSocket $_wsPort' : 'TLS ${config.port}';
      _backoffS = 2;
      notifyListeners();
    } catch (e) {
      final msg = '$e';
      final auth = msg.contains('notAuthorized') || msg.contains('badUsername');
      error = auth
          ? '$label брокер: неверный логин или пароль'
          : '$label брокер (${ws ? 'WebSocket $_wsPort' : 'порт ${config.port}'}): '
                '${e is SocketException ? (e.osError?.message ?? e.message) : msg}';
      if (!auth) _useWs = !ws; // try the other way next time
      connected = false;
      if (identical(_client, c)) _client = null;
      c.disconnect();
      notifyListeners();
      _scheduleRetry();
    } finally {
      _connecting = false;
    }
  }

  int get _wsPort => config.host.contains('hivemq')
      ? 8884
      : config.host.contains('flespi')
          ? 443
          : 8084;

  void _scheduleRetry() {
    if (_stopped) return;
    _retry?.cancel();
    _retry = Timer(Duration(seconds: _backoffS), _connect);
    _backoffS = min(_backoffS * 2, 60);
  }

  void _failPending(String why) {
    for (final c in _pending.values) {
      if (!c.isCompleted) c.completeError(LinkException(why));
    }
    _pending.clear();
  }

  void _onMessages(List<MqttReceivedMessage<MqttMessage>> msgs) {
    for (final m in msgs) {
      final parts = m.topic.split('/');
      if (parts.length != 3 || parts[0] != 'tor') continue;
      final pub = m.payload as MqttPublishMessage;
      final String text;
      try {
        text = utf8.decode(pub.payload.message);
      } catch (_) {
        continue;
      }
      if (parts[2] == 'status') {
        _onStatus(parts[1], text);
      } else if (parts[2] == 'res') {
        _onReply(text);
      }
    }
  }

  void _onStatus(String id, String text) {
    if (text.isEmpty) {
      presence.remove(id); // retained message cleared
      onPresence(CloudPresence(id, const {}));
      return;
    }
    try {
      final p = CloudPresence(id, jsonDecode(text) as Map);
      presence[id] = p;
      onPresence(p);
      notifyListeners();
    } catch (_) {}
  }

  void _onReply(String text) {
    final Map j;
    try {
      j = jsonDecode(text) as Map;
    } catch (_) {
      return;
    }
    final c = _pending.remove('${j['id']}');
    if (c == null || c.isCompleted) return; // another app's request
    if (j['ok'] == true) {
      c.complete(j['data']);
    } else {
      c.completeError(ApiException('${j['error'] ?? 'error'}'));
    }
  }

  bool isOnline(String id) => connected && presence[id]?.online == true;

  Future<dynamic> request(
    String deviceId,
    String cmd,
    Map<String, dynamic> args,
    Duration timeout,
  ) async {
    final c = _client;
    if (c == null || !connected) throw LinkException('нет связи с облаком');
    final rid = '$_session-${_nextId++}';
    final done = Completer<dynamic>();
    _pending[rid] = done;
    final b = MqttClientPayloadBuilder()
      ..addUTF8String(jsonEncode({...args, 'id': rid, 'cmd': cmd}));
    c.publishMessage('tor/$deviceId/req', MqttQos.atMostOnce, b.payload!);
    try {
      return await done.future.timeout(timeout);
    } on TimeoutException {
      throw LinkException('контроллер не ответил через облако');
    } finally {
      _pending.remove(rid);
    }
  }
}

/// The app's connection to the cloud: the main broker and, when set, the
/// backup one, both at once. A controller may sit on either (it moves to the
/// backup while the main one is down): commands go where it is online.
class CloudHub extends ChangeNotifier {
  CloudHub(this.config) {
    _setup();
  }

  CloudConfig config;
  final _brokers = <_Broker>[];
  bool _started = false;

  /// Every controller seen, online on any broker.
  final presence = <String, CloudPresence>{};
  final _presenceCtl = StreamController<CloudPresence>.broadcast();
  Stream<CloudPresence> get presenceStream => _presenceCtl.stream;

  void _setup() {
    for (final b in _brokers) {
      b.removeListener(notifyListeners);
      b.stop();
    }
    _brokers.clear();
    presence.clear();
    if (config.isSet) _brokers.add(_Broker(config, 'основной', _merge));
    if (config.hasBackup) {
      _brokers.add(_Broker(config.backup!, 'запасной', _merge));
    }
    for (final b in _brokers) {
      b.addListener(notifyListeners);
    }
  }

  void _merge(CloudPresence p) {
    CloudPresence? best;
    for (final b in _brokers) {
      final q = b.presence[p.id];
      if (q != null && q.online) {
        best = q;
        break;
      }
      best ??= q;
    }
    final now = best ?? CloudPresence(p.id, const {});
    presence[p.id] = now;
    _presenceCtl.add(now);
    notifyListeners();
  }

  bool get connected => _brokers.any((b) => b.connected);

  /// "TLS 8883" or, with a backup: "основной: TLS 8883, запасной: TLS 8883".
  String get via {
    final on = _brokers.where((b) => b.connected).toList();
    if (_brokers.length == 1) return on.isEmpty ? '' : on.first.via;
    return on.map((b) => '${b.label}: ${b.via}').join(', ');
  }

  String? get error {
    final e = [
      for (final b in _brokers)
        if (!b.connected && b.error != null) b.error!,
    ];
    return e.isEmpty ? null : e.join('\n');
  }

  void start() {
    _started = true;
    for (final b in _brokers) {
      b.start();
    }
  }

  Future<void> stop() async {
    _started = false;
    for (final b in _brokers) {
      await b.stop();
    }
  }

  Future<void> reconfigure(CloudConfig c) async {
    await stop();
    config = c;
    _setup();
    notifyListeners();
    start();
  }

  _Broker? _brokerFor(String id) {
    for (final b in _brokers) {
      if (b.isOnline(id)) return b;
    }
    return null;
  }

  bool isOnline(String id) => _brokerFor(id) != null;

  /// Which broker the controller is on now ("основной" / "запасной"), or null.
  String? brokerOf(String id) =>
      _brokers.length > 1 ? _brokerFor(id)?.label : null;

  Future<dynamic> request(
    String deviceId,
    String cmd,
    Map<String, dynamic> args,
    Duration timeout,
  ) {
    final b = _brokerFor(deviceId);
    if (b == null || !_started) {
      throw LinkException('нет связи с облаком');
    }
    return b.request(deviceId, cmd, args, timeout);
  }
}

/// One controller through the broker.
class CloudLink implements ControllerLink {
  CloudLink(this.hub, this.deviceId);

  final CloudHub hub;
  final String deviceId;
  final _queue = SerialQueue();
  bool _closed = false;

  @override
  LinkKind get kind => LinkKind.cloud;

  @override
  String get address => 'облако';

  @override
  bool get isOpen => !_closed && hub.isOnline(deviceId);

  @override
  Future<dynamic> request(
    String cmd, {
    Map<String, dynamic> args = const {},
    Duration timeout = const Duration(seconds: 3),
  }) {
    if (!isOpen) throw LinkException('нет связи через облако');
    // The internet adds latency: give every command a few extra seconds.
    final t = timeout + const Duration(seconds: 5);
    return _queue.run(() => hub.request(deviceId, cmd, args, t));
  }

  @override
  Future<void> close() async {
    _closed = true;
  }
}
