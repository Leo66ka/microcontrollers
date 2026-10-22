import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:bonsoir/bonsoir.dart';
import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'device.dart';
import 'link/cloud_link.dart';
import 'link/http_link.dart';
import 'link/link.dart';
import 'link/serial_link.dart';

/// mDNS service type announced by every controller.
const torServiceType = '_tor._tcp';

/// Finds controllers (USB, mDNS, manually added addresses) and keeps one
/// [PumpDevice] per controller id, whichever way it is reachable.
class DeviceRegistry extends ChangeNotifier {
  final devices = <String, PumpDevice>{};

  BonsoirDiscovery? _mdns;

  /// Remote access through the MQTT broker (null until start()).
  CloudHub? cloud;
  Timer? _usbTimer;
  Timer? _manualTimer;
  final _usbBusy = <String>{};
  final _usbFailed = <String, DateTime>{};
  final _httpProbing = <String>{};
  List<String> manualHosts = [];

  /// Controllers seen before: id -> {"host": "192.168.1.50", "port": 80, "name": "..."}.
  /// Lets the app reconnect over Wi-Fi next time, without USB or mDNS.
  Map<String, Map<String, dynamic>> known = {};
  bool mdnsRunning = false;

  /// While flashing over USB the app must not hold any serial port.
  bool usbPaused = false;

  Future<void> pauseUsb() async {
    usbPaused = true;
    for (final d in devices.values) {
      await d.usb?.closeAndWait();
    }
    notifyListeners();
  }

  void resumeUsb() {
    usbPaused = false;
    _usbFailed.clear();
    notifyListeners();
  }

  String? mdnsError;

  /// Backup search without mDNS: asks every address of the local /24 network.
  String lanScanState = '';
  bool lanScanning = false;
  Timer? _lanTimer;

  List<PumpDevice> get sorted =>
      devices.values.toList()..sort((a, b) => a.name.compareTo(b.name));

  Future<void> start() async {
    final prefs = await SharedPreferences.getInstance();
    manualHosts = prefs.getStringList('manual_hosts') ?? [];
    try {
      final raw = jsonDecode(prefs.getString('known_devices') ?? '{}') as Map;
      known = {
        for (final e in raw.entries)
          '${e.key}': (e.value as Map).cast<String, dynamic>(),
      };
    } catch (_) {
      known = {};
    }
    for (final e in known.entries) {
      _device(e.key).cachedName = e.value['name'] as String?;
    }

    if (serialSupported) {
      _scanUsb();
      _usbTimer = Timer.periodic(
        const Duration(milliseconds: 1500),
        (_) => _scanUsb(),
      );
    }
    _probeManual();
    _manualTimer = Timer.periodic(
      const Duration(seconds: 5),
      (_) => _probeManual(),
    );
    _startMdns();
    _startCloud(await CloudConfig.load());
    // Some phones (Android NSD) find nothing over mDNS: scan the network too,
    // at start and every 2 minutes while no controller is on Wi-Fi.
    Future.delayed(const Duration(seconds: 4), scanLan);
    _lanTimer = Timer.periodic(const Duration(minutes: 2), (_) {
      if (!devices.values.any((d) => d.hasWifi)) scanLan();
    });
  }

  // ------------------------------------------------------------ LAN scan

  Future<void> scanLan() async {
    if (lanScanning) return;
    lanScanning = true;
    lanScanState = 'ищу адрес телефона в сети…';
    notifyListeners();
    var found = 0;
    try {
      final nets = <String>{};
      for (final i in await NetworkInterface.list(
        type: InternetAddressType.IPv4,
      )) {
        for (final a in i.addresses) {
          final p = a.address.split('.');
          final private =
              p[0] == '10' ||
              (p[0] == '192' && p[1] == '168') ||
              (p[0] == '172' &&
                  (int.tryParse(p[1]) ?? 0) >= 16 &&
                  (int.tryParse(p[1]) ?? 0) <= 31);
          if (private && !a.isLoopback) nets.add('${p[0]}.${p[1]}.${p[2]}');
        }
      }
      if (nets.isEmpty) {
        lanScanState = 'нет подключения к Wi-Fi';
        return;
      }
      for (final net in nets) {
        lanScanState = 'проверяю $net.1–254…';
        notifyListeners();
        final hosts = [for (var h = 1; h < 255; h++) '$net.$h'];
        const batch = 48;
        for (var i = 0; i < hosts.length; i += batch) {
          final part = hosts.sublist(i, (i + batch).clamp(0, hosts.length));
          final open = await Future.wait(part.map(_port80Open));
          for (var k = 0; k < part.length; k++) {
            if (!open[k]) continue;
            if (await probeHttp(part[k]) != null) found++;
          }
        }
      }
      lanScanState = 'поиск по сети ${nets.join(', ')}.x: найдено $found';
    } catch (e) {
      lanScanState = 'поиск по сети: ошибка $e';
    } finally {
      lanScanning = false;
      notifyListeners();
    }
  }

  static Future<bool> _port80Open(String host) async {
    try {
      final s = await Socket.connect(
        host,
        80,
        timeout: const Duration(milliseconds: 700),
      );
      s.destroy();
      return true;
    } catch (_) {
      return false;
    }
  }

  // ------------------------------------------------------------ USB

  /// Boards on USB that do not run our program: blank / erased (ROM bootloader)
  /// or other firmware that does not answer. They can be flashed from the library.
  List<SerialPortInfo> newBoards = [];

  void _scanUsb() {
    if (usbPaused) return;
    final ports = listSerialPorts().where((p) => p.isEspressif).toList();
    final present = ports.map((p) => p.path).toSet();

    final fresh = <SerialPortInfo>[];
    for (final p in ports) {
      if (p.isBootloader) {
        fresh.add(p);
        continue;
      }
      final inUse = devices.values.any((d) => d.usb?.path == p.path);
      if (inUse || _usbBusy.contains(p.path)) continue;
      final failedAt = _usbFailed[p.path];
      if (failedAt != null) fresh.add(p); // did not answer as a controller
      if (failedAt != null &&
          DateTime.now().difference(failedAt) < const Duration(seconds: 5)) {
        continue;
      }
      _connectUsb(p.path);
    }
    _usbFailed.removeWhere((k, _) => !present.contains(k));
    String key(List<SerialPortInfo> l) =>
        l.map((p) => '${p.path}:${p.pid}').join(',');
    if (key(fresh) != key(newBoards)) {
      newBoards = fresh;
      notifyListeners();
    }
  }

  Future<void> _connectUsb(String path) async {
    _usbBusy.add(path);
    try {
      final link = SerialLink.open(path);
      if (link == null) {
        _usbFailed[path] = DateTime.now();
        debugPrint('USB $path: ${SerialLink.lastOpenError}');
        return;
      }
      dynamic info;
      for (var i = 0; i < 3 && info == null; i++) {
        try {
          info = await link.request(
            'info',
            timeout: const Duration(seconds: 2),
          );
        } catch (_) {
          await Future.delayed(const Duration(milliseconds: 300));
        }
      }
      final id = info is Map ? info['id'] as String? : null;
      if (id == null) {
        await link.close();
        _usbFailed[path] = DateTime.now();
        return;
      }
      final dev = _device(id);
      dev.attachUsb(link);
      _afterInfo(dev, info as Map);
      notifyListeners();
    } finally {
      _usbBusy.remove(path);
    }
  }

  // ------------------------------------------------------------ Wi-Fi

  /// Tries http://host/api; on success attaches the link to the right device.
  Future<String?> probeHttp(
    String host, {
    int port = 80,
    String? expectId,
  }) async {
    final key = '$host:$port';
    if (_httpProbing.contains(key)) return null;
    // already connected to that address?
    for (final d in devices.values) {
      if (d.hasWifi && d.wifi!.address == (port == 80 ? host : key)) {
        return d.id;
      }
    }
    _httpProbing.add(key);
    final link = HttpLink(host, port: port);
    try {
      final info = await link.request(
        'info',
        timeout: const Duration(seconds: 3),
      );
      final id = info is Map ? info['id'] as String? : null;
      if (id == null || (expectId != null && id != expectId)) {
        await link.close();
        return null;
      }
      final dev = _device(id);
      dev.attachWifi(link);
      _afterInfo(dev, info as Map);
      _remember(id, host, port, info['name'] as String?);
      notifyListeners();
      return id;
    } catch (_) {
      await link.close();
      return null;
    } finally {
      _httpProbing.remove(key);
    }
  }

  // ------------------------------------------------------------ cloud

  void _startCloud(CloudConfig c) {
    final hub = CloudHub(c);
    cloud = hub;
    hub.addListener(notifyListeners);
    hub.presenceStream.listen((p) {
      final d = _device(p.id);
      if (p.name.isNotEmpty && d.info == null) d.cachedName = p.name;
      if (p.online) d.attachCloud(CloudLink(hub, p.id));
    });
    hub.start();
  }

  /// New broker address or login for the app (null = remote access off).
  Future<void> setCloudConfig(CloudConfig? c) async {
    await CloudConfig.save(c);
    await cloud?.reconfigure(c ?? CloudConfig.empty);
  }

  void _afterInfo(PumpDevice dev, Map info) {
    // The device told us its Wi-Fi address (e.g. over USB): use it too.
    final wifi = info['wifi'];
    if (wifi is Map &&
        wifi['connected'] == true &&
        wifi['ip'] is String &&
        (wifi['ip'] as String).isNotEmpty) {
      if (!dev.hasWifi) probeHttp(wifi['ip'] as String, expectId: dev.id);
    }
  }

  Future<void> _remember(String id, String host, int port, String? name) async {
    final entry = {
      'host': host,
      'port': port,
      'name': name ?? known[id]?['name'],
    };
    if (jsonEncode(known[id]) == jsonEncode(entry)) return;
    known[id] = entry;
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString('known_devices', jsonEncode(known));
  }

  /// Removes a controller from the list and from memory.
  Future<void> forget(String id) async {
    known.remove(id);
    final d = devices.remove(id);
    d?.dispose();
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString('known_devices', jsonEncode(known));
    notifyListeners();
  }

  void _probeManual() {
    // last known addresses of controllers seen before
    for (final e in known.entries) {
      final d = devices[e.key];
      if (d != null && d.hasWifi) continue;
      final host = e.value['host'];
      if (host is String && host.isNotEmpty) {
        probeHttp(
          host,
          port: (e.value['port'] as num?)?.toInt() ?? 80,
          expectId: e.key,
        );
      }
    }
    for (final h in manualHosts) {
      final parts = h.split(':');
      probeHttp(
        parts[0],
        port: parts.length > 1 ? int.tryParse(parts[1]) ?? 80 : 80,
      );
    }
    // re-check devices whose info now has an IP but no Wi-Fi link yet
    for (final d in devices.values) {
      final w = d.info?.wifi;
      if (w != null && w.connected && w.ip.isNotEmpty && !d.hasWifi) {
        probeHttp(w.ip, expectId: d.id);
      }
      // Wi-Fi link that keeps failing while USB works: drop it, mDNS/info will re-add it
      if (d.hasWifi &&
          d.hasUsb &&
          d.preferred == LinkKind.usb &&
          d.info?.wifi.connected == false) {
        d.dropWifi();
      }
    }
  }

  Future<bool> addManualHost(String host) async {
    host = host
        .trim()
        .replaceFirst(RegExp(r'^https?://'), '')
        .replaceAll('/', '');
    if (host.isEmpty) return false;
    final parts = host.split(':');
    final id = await probeHttp(
      parts[0],
      port: parts.length > 1 ? int.tryParse(parts[1]) ?? 80 : 80,
    );
    if (id == null) return false;
    if (!manualHosts.contains(host)) {
      manualHosts.add(host);
      final prefs = await SharedPreferences.getInstance();
      await prefs.setStringList('manual_hosts', manualHosts);
    }
    return true;
  }

  // ------------------------------------------------------------ mDNS

  Future<void> _startMdns() async {
    try {
      final d = BonsoirDiscovery(type: torServiceType);
      await d.initialize().timeout(const Duration(seconds: 10));
      d.eventStream?.listen((event) {
        switch (event) {
          case BonsoirDiscoveryServiceFoundEvent():
            event.service.resolve(d.serviceResolver);
          case BonsoirDiscoveryServiceResolvedEvent():
            _onResolved(event.service);
          case BonsoirDiscoveryServiceUpdatedEvent():
            _onResolved(event.service);
          default:
            break;
        }
      });
      await d.start().timeout(const Duration(seconds: 10));
      _mdns = d;
      mdnsRunning = true;
    } on TimeoutException {
      mdnsError = 'не отвечает (ищу перебором адресов)';
    } catch (e) {
      mdnsError = '$e';
      debugPrint('mDNS failed: $e');
    }
    notifyListeners();
  }

  void _onResolved(BonsoirService s) {
    final id = s.attributes['id'];
    final host =
        s.hostAddresses.where((a) => !a.contains(':')).firstOrNull ??
        s.hostAddress ??
        s.hostname;
    if (host == null || host.isEmpty) return;
    probeHttp(
      host.endsWith('.') ? host.substring(0, host.length - 1) : host,
      port: s.port,
      expectId: id,
    );
  }

  // ------------------------------------------------------------

  PumpDevice _device(String id) => devices.putIfAbsent(id, () {
    final d = PumpDevice(id);
    d.addListener(notifyListeners);
    return d;
  });

  /// Stops discovery and closes all links, waiting for the native side.
  Future<void> close() async {
    await cloud?.stop();
    _usbTimer?.cancel();
    _manualTimer?.cancel();
    _lanTimer?.cancel();
    final m = _mdns;
    _mdns = null;
    if (m != null) await m.stop();
    for (final d in devices.values) {
      await d.usb?.closeAndWait();
    }
    dispose();
  }

  @override
  void dispose() {
    _usbTimer?.cancel();
    _manualTimer?.cancel();
    _mdns?.stop();
    for (final d in devices.values) {
      d.dispose();
    }
    super.dispose();
  }
}
