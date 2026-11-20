import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:isolate';
import 'dart:typed_data';

import 'package:flutter_libserialport/flutter_libserialport.dart';

import 'link.dart';

const espressifVid = 0x303A;

/// ROM download mode (flashing) of the ESP32-S2 uses this PID; our firmware uses TinyUSB PIDs.
const espRomPid = 0x0002;

/// USB-Serial-JTAG of the ESP32-S3 (also C3/C6): its ROM download mode shows up with
/// this PID. esptool can reset such a board into the bootloader by itself.
const espUsbJtagPid = 0x1001;

/// USB serial is available on desktop only (macOS, Windows, Linux).
bool get serialSupported =>
    Platform.isMacOS || Platform.isWindows || Platform.isLinux;

class SerialPortInfo {
  SerialPortInfo(this.path, this.vid, this.pid, this.product);
  final String path;
  final int? vid;
  final int? pid;
  final String? product;

  bool get isEspressif => vid == espressifVid;
  bool get isUsbJtag => isEspressif && pid == espUsbJtagPid;

  /// Ready for esptool: ROM download mode (S2) or the USB-Serial-JTAG (S3).
  bool get isBootloader =>
      isEspressif && (pid == espRomPid || pid == espUsbJtagPid);
}

Future<List<SerialPortInfo>>? _listing;

/// [listSerialPorts] off the UI thread. On Windows libserialport reads each
/// device's USB string descriptors, and a frozen board (an ESP32-S2 whose ROM
/// USB hung) does not answer for minutes: done here, it froze the whole app.
/// Calls made while one is running share its result.
Future<List<SerialPortInfo>> listSerialPortsAsync() {
  if (!serialSupported) return Future.value(const []);
  return _listing ??= Isolate.run(listSerialPorts)
      .whenComplete(() => _listing = null);
}

List<SerialPortInfo> listSerialPorts() {
  if (!serialSupported) return const [];
  final result = <SerialPortInfo>[];
  for (final name in SerialPort.availablePorts) {
    final p = SerialPort(name);
    try {
      int? vid, pid;
      String? product;
      if (p.transport == SerialPortTransport.usb) {
        vid = p.vendorId;
        pid = p.productId;
        product = p.productName;
      }
      result.add(SerialPortInfo(name, vid, pid, product));
    } catch (_) {
      // port vanished while we were looking at it
    } finally {
      p.dispose();
    }
  }
  return result;
}

/// Controller over the USB cable. The port stays open while the app runs.
/// Lines starting with "@TOR " are replies, everything else is the device log.
///
/// Reading is done with non-blocking reads from a timer on the main isolate.
/// The plugin's SerialPortReader runs a native wait loop in a separate isolate
/// that cannot be stopped; after the cable is pulled it keeps using the freed
/// port and corrupts memory (the app crashed on every replug).
class SerialLink implements ControllerLink {
  SerialLink._(this.path, this._port) {
    _poll = Timer.periodic(
      const Duration(milliseconds: 20),
      (_) => _readSome(),
    );
  }

  /// Opens the port, or returns null (with a reason in [lastOpenError]).
  static SerialLink? open(String path) {
    final port = SerialPort(path);
    if (!port.openReadWrite()) {
      lastOpenError = SerialPort.lastError?.message ?? 'cannot open';
      port.dispose();
      return null;
    }
    final cfg = SerialPortConfig()
      ..baudRate =
          115200 // never 1200: that baud rate reboots the board into flashing mode
      ..bits = 8
      ..parity = SerialPortParity.none
      ..stopBits = 1
      ..setFlowControl(SerialPortFlowControl.none)
      ..dtr = SerialPortDtr.on
      ..rts = SerialPortRts.on;
    // The port takes ownership of cfg and frees it in port.dispose():
    // disposing it here as well was a double free (crash on replug).
    port.config = cfg;
    return SerialLink._(path, port);
  }

  static String? lastOpenError;

  final String path;
  final SerialPort _port;
  late final Timer _poll;
  final _queue = SerialQueue();
  final _pending = <int, Completer<dynamic>>{};
  /// One decoder for the whole stream: a letter split between two USB reads
  /// is kept until its second half comes, instead of turning into garbage.
  final _decoded = StringBuffer();
  late final _decoder = const Utf8Decoder(
    allowMalformed: true,
  ).startChunkedConversion(StringConversionSink.fromStringSink(_decoded));
  final _logCtrl = StreamController<String>.broadcast();
  String _buf = '';
  int _nextId = 1;
  bool _open = true;

  /// Device log lines (ESP_LOG output).
  Stream<String> get logs => _logCtrl.stream;

  final _closedCtrl = Completer<void>();
  Future<void> get onClosed => _closedCtrl.future;

  @override
  LinkKind get kind => LinkKind.usb;

  @override
  String get address => path;

  @override
  bool get isOpen => _open;

  static final _ansi = RegExp(r'\x1B\[[0-9;]*m');

  void _readSome() {
    if (!_open) return;
    try {
      final n = _port.bytesAvailable;
      if (n < 0) {
        _fail('USB disconnected');
        return;
      }
      if (n == 0) return;
      final data = _port.read(n > 4096 ? 4096 : n); // non-blocking
      if (data.isNotEmpty) _onData(data);
    } catch (_) {
      _fail('USB disconnected');
    }
  }

  void _onData(Uint8List data) {
    _decoder.add(data);
    _buf += _decoded.toString();
    _decoded.clear();
    int nl;
    while ((nl = _buf.indexOf('\n')) >= 0) {
      final line = _buf
          .substring(0, nl)
          .replaceAll('\r', '')
          .replaceAll(_ansi, '');
      _buf = _buf.substring(nl + 1);
      if (line.startsWith('@TOR ')) {
        _onReply(line.substring(5));
      } else if (line.trim().isNotEmpty) {
        _logCtrl.add(line);
      }
    }
    if (_buf.length > 8192) _buf = ''; // garbage without newlines
  }

  void _onReply(String json) {
    dynamic reply;
    try {
      reply = jsonDecode(json);
    } on FormatException {
      return;
    }
    if (reply is! Map) return;
    final c = _pending.remove(reply['id']);
    if (c == null || c.isCompleted) return;
    if (reply['ok'] == true) {
      c.complete(reply['data']);
    } else {
      c.completeError(ApiException('${reply['error'] ?? 'error'}'));
    }
  }

  void _fail(String why) {
    if (!_open) return;
    _open = false;
    for (final c in _pending.values) {
      if (!c.isCompleted) c.completeError(LinkException(why));
    }
    _pending.clear();
    _dispose();
  }

  @override
  Future<dynamic> request(
    String cmd, {
    Map<String, dynamic> args = const {},
    Duration timeout = const Duration(seconds: 3),
  }) {
    if (!_open) throw LinkException('USB closed');
    return _queue.run(() async {
      if (!_open) throw LinkException('USB closed');
      final id = _nextId++;
      final c = Completer<dynamic>();
      _pending[id] = c;
      final line = '${jsonEncode({...args, 'id': id, 'cmd': cmd})}\n';
      try {
        _port.write(Uint8List.fromList(utf8.encode(line)), timeout: 500);
      } catch (e) {
        _pending.remove(id);
        _fail('write failed');
        throw LinkException('USB write failed');
      }
      try {
        return await c.future.timeout(timeout);
      } on TimeoutException {
        _pending.remove(id);
        throw LinkException('no answer over USB');
      }
    });
  }

  Future<void> _dispose() async {
    _poll.cancel(); // nothing else touches the native port after this
    _logCtrl.close();
    if (!_closedCtrl.isCompleted) _closedCtrl.complete();
    try {
      // The TinyUSB firmware ignores DTR/RTS, so closing the port is safe for the board.
      _port.close();
    } catch (_) {}
    _port.dispose();
  }

  @override
  Future<void> close() async => _fail('closed');

  /// Closes and waits until the native port is released.
  Future<void> closeAndWait() async {
    if (!_open) return;
    _open = false;
    for (final c in _pending.values) {
      if (!c.isCompleted) c.completeError(LinkException('closed'));
    }
    _pending.clear();
    await _dispose();
  }
}
