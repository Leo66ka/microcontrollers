/// Transport to one controller. The protocol is the same over Wi-Fi and USB:
/// `{"id":1,"cmd":"status",...}` -> `{"id":1,"ok":true,"data":{...}}`.
library;

import 'dart:async';

enum LinkKind { usb, wifi, ble, cloud }

extension LinkKindLabel on LinkKind {
  String get label => switch (this) {
    LinkKind.usb => 'USB',
    LinkKind.wifi => 'Wi-Fi',
    LinkKind.ble => 'Bluetooth',
    LinkKind.cloud => 'Интернет',
  };
}

/// The controller answered `ok: false`.
class ApiException implements Exception {
  ApiException(this.message);
  final String message;
  @override
  String toString() => message;
}

/// The transport failed (no answer, port gone, network error).
class LinkException implements Exception {
  LinkException(this.message);
  final String message;
  @override
  String toString() => message;
}

abstract class ControllerLink {
  LinkKind get kind;

  /// Human readable address: "192.168.1.20" or "/dev/cu.usbmodem…".
  String get address;

  bool get isOpen;

  /// Sends one command, returns the reply's `data` (any JSON value).
  Future<dynamic> request(
    String cmd, {
    Map<String, dynamic> args = const {},
    Duration timeout = const Duration(seconds: 3),
  });

  Future<void> close();
}

/// Runs async jobs one after another (the controller handles one request at a time).
class SerialQueue {
  Future<void> _tail = Future.value();

  Future<T> run<T>(Future<T> Function() job) {
    final result = _tail.then((_) => job());
    _tail = result.then((_) {}, onError: (_) {});
    return result;
  }
}
