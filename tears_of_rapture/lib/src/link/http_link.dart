import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'link.dart';

/// Controller over the local network: POST http://host/api with a JSON body.
class HttpLink implements ControllerLink {
  HttpLink(this.host, {this.port = 80})
    : _client = _newClient(const Duration(seconds: 2));

  final String host;
  final int port;
  final HttpClient _client;
  final _queue = SerialQueue();
  int _nextId = 1;
  bool _closed = false;

  @override
  LinkKind get kind => LinkKind.wifi;

  @override
  String get address => port == 80 ? host : '$host:$port';

  @override
  bool get isOpen => !_closed;

  @override
  Future<dynamic> request(
    String cmd, {
    Map<String, dynamic> args = const {},
    Duration timeout = const Duration(seconds: 3),
  }) {
    if (_closed) throw LinkException('closed');
    return _queue.run(
      () => _guarded(() async {
        final body = jsonEncode({...args, 'id': _nextId++, 'cmd': cmd});
        HttpClientRequest? req;
        try {
          final uri = Uri(scheme: 'http', host: host, port: port, path: '/api');
          req = await _quiet(_client.postUrl(uri)).timeout(timeout);
          // One connection per request, closed after the reply: the controller
          // has only ~10 sockets, idle kept-alive ones would use them up.
          req.persistentConnection = false;
          // The ESP32 HTTP server does not accept chunked bodies: always send Content-Length.
          final bytes = utf8.encode(body);
          req.headers.contentType = ContentType.json;
          req.contentLength = bytes.length;
          req.add(bytes);
          final resp = await _quiet(req.close()).timeout(timeout);
          final text = await _quiet(
            resp.transform(const Utf8Decoder(allowMalformed: true)).join(),
          ).timeout(timeout);
          if (resp.statusCode != 200) {
            throw LinkException('HTTP ${resp.statusCode}');
          }
          return _unwrap(jsonDecode(text));
        } on TimeoutException {
          // drop the connection: left open it would hold a socket on the controller
          req?.abort();
          throw LinkException('no answer from $address');
        } on SocketException catch (e) {
          throw LinkException('network: ${e.osError?.message ?? e.message}');
        } on HttpException catch (e) {
          throw LinkException('http: ${e.message}');
        } on FormatException {
          throw LinkException('bad reply');
        }
      }),
    );
  }

  /// Sends a firmware image to POST /ota. [onProgress] gets 0..1 while uploading.
  /// Returns the reply's data ({version, build, date, message}).
  Future<Map<String, dynamic>> uploadFirmware(
    Uint8List image, {
    void Function(double)? onProgress,
    bool allowOther = false,
  }) {
    if (_closed) throw LinkException('closed');
    return _queue.run(
      () => _guarded(() async {
        final client = _newClient(const Duration(seconds: 5));
        try {
          final uri = Uri(
            scheme: 'http',
            host: host,
            port: port,
            path: '/ota',
            query: allowOther ? 'allow_other=1' : null,
          );
          final req = await client.postUrl(uri);
          req.persistentConnection = false;
          req.headers.contentType = ContentType.binary;
          req.contentLength =
              image.length; // the ESP32 server needs Content-Length
          const chunk = 16 * 1024;
          for (var off = 0; off < image.length; off += chunk) {
            final end = off + chunk < image.length ? off + chunk : image.length;
            req.add(image.sublist(off, end));
            await req.flush();
            onProgress?.call(end / image.length);
          }
          final resp = await _quiet(req.close())
              .timeout(const Duration(seconds: 60));
          final text = await resp
              .transform(const Utf8Decoder(allowMalformed: true))
              .join();
          final data = _unwrap(jsonDecode(text));
          return data is Map
              ? data.cast<String, dynamic>()
              : <String, dynamic>{};
        } on TimeoutException {
          throw LinkException('контроллер не подтвердил запись прошивки');
        } on SocketException catch (e) {
          throw LinkException(
            'связь прервалась: ${e.osError?.message ?? e.message}',
          );
        } on FormatException {
          throw LinkException('непонятный ответ контроллера');
        } finally {
          client.close();
        }
      }),
    );
  }

  @override
  Future<void> close() async {
    _closed = true;
    // Not force: force-closing while a connect is in progress raises an
    // unhandled "Connection attempt cancelled" inside dart:io.
    _client.close();
  }
}

/// Runs one HTTP job in its own error zone. Its result and errors reach the caller
/// as usual; stray late errors from inside dart:io (e.g. "Connection attempt
/// cancelled" after the job already failed) are dropped instead of surfacing as
/// uncaught exceptions that stop the debugger.
Future<T> _guarded<T>(Future<T> Function() job) {
  final done = Completer<T>();
  runZonedGuarded(
    () async {
      try {
        final r = await job();
        if (!done.isCompleted) done.complete(r);
      } catch (e, st) {
        if (!done.isCompleted) done.completeError(e, st);
      }
    },
    (e, st) {
      if (!done.isCompleted) done.completeError(e, st);
    },
  );
  return done.future;
}

/// HttpClient whose connect attempts give up after [timeout].
/// HttpClient.connectionTimeout is not used: when it fires, dart:io leaks an
/// unhandled "Connection attempt cancelled" error (seen while the controller
/// reboots). Cancelling the attempt ourselves routes the error to the request.
HttpClient _newClient(Duration timeout) =>
    HttpClient()
      ..connectionFactory = (uri, proxyHost, proxyPort) async {
        final task = await Socket.startConnect(uri.host, uri.port);
        final timer = Timer(timeout, task.cancel);
        task.socket.then((_) => timer.cancel(), onError: (_) => timer.cancel());
        return task;
      };

/// After `.timeout()` fires, a late error of the original future would be
/// unhandled (e.g. "connection attempt cancelled" when the link closes).
Future<T> _quiet<T>(Future<T> f) {
  f.ignore();
  return f;
}

dynamic _unwrap(dynamic reply) {
  if (reply is! Map) throw LinkException('bad reply');
  if (reply['ok'] != true) throw ApiException('${reply['error'] ?? 'error'}');
  return reply['data'];
}
