// End-to-end test against a real controller on USB:
// ignore_for_file: avoid_print
//   flutter test integration_test/board_test.dart -d macos
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:tears_of_rapture/src/device.dart';
import 'package:tears_of_rapture/src/models.dart';
import 'package:tears_of_rapture/src/link/serial_link.dart';
import 'package:tears_of_rapture/src/registry.dart';

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  // One registry for all tests: mDNS discovery must not be started twice in one process.
  final reg = DeviceRegistry();
  var started = false;

  testWidgets('finds the board over USB and controls the pump', (tester) async {
    await tester.runAsync(() async {
      if (!started) await reg.start();
      started = true;
    });

    PumpDevice? d;
    for (var i = 0; i < 40 && d == null; i++) {
      await tester.runAsync(
        () => Future.delayed(const Duration(milliseconds: 250)),
      );
      d = reg.devices.values.where((x) => x.hasUsb).firstOrNull;
    }
    expect(d, isNotNull, reason: 'no controller found on USB');
    final dev = d!;

    await tester.runAsync(() async {
      await dev.refreshInfo();
      await dev.refreshConfig();
      print(
        'found ${dev.id} "${dev.name}" fw ${dev.info!.fw}, wifi ip "${dev.info!.wifi.ip}"',
      );

      await dev.command('status');
      final before = dev.status!;
      print(
        'status: pump=${before.pumpOn} phase=${before.phase.name} ulp=${before.ulpAlive}',
      );
      expect(before.ulpAlive, isTrue);

      // logs arrive over USB as well
      await dev.command('set_mode', args: {'mode': 'auto'});
      await Future.delayed(const Duration(milliseconds: 300));
      final usbLogs = dev.log
          .where((l) => !l.fromApp)
          .map((l) => l.text)
          .toList();
      print(
        'device log lines received: ${usbLogs.length}  last: ${usbLogs.isEmpty ? '-' : usbLogs.last}',
      );
      expect(usbLogs.any((l) => l.contains('set_mode')), isTrue);

      // Shutdown condition with short timings. GPIO14 is not wired on the desk -> no pressure.
      final saved = dev.config!;
      await dev.saveConfig(
        PumpConfig(
          mode: 'auto',
          debounceMs: 300,
          checkMs: 5000,
          maxRunMs: 0,
          pauseMs: 10000,
        ),
      );
      await dev.start();
      expect(dev.status!.phase, PumpPhase.run);
      expect(dev.status!.pumpOn, isTrue);
      final dryBefore = dev.status!.dryCount;
      await Future.delayed(const Duration(milliseconds: 5800));
      await dev.command('status');
      print(
        'after 5.8 s without pressure: pump=${dev.status!.pumpOn} phase=${dev.status!.phase.name} '
        'stop=${dev.status!.stopReason} restart in ${dev.status!.pauseLeftMs} ms',
      );
      if (!dev.status!.pressure) {
        expect(dev.status!.phase, PumpPhase.stopped);
        expect(dev.status!.pumpOn, isFalse);
        expect(dev.status!.stopReason, 'no_pressure');
        expect(dev.status!.dryCount, dryBefore + 1);
      }

      // start from the app works during the pause; stop works too
      await dev.start();
      expect(dev.status!.pumpOn, isTrue);
      expect(dev.status!.startReason, 'app');
      await dev.stop();
      expect(dev.status!.pumpOn, isFalse);
      expect(dev.status!.stopReason, 'app');

      await dev.saveConfig(saved); // back to the real settings
      await dev.start();

      // Wi-Fi list management over USB (a made-up network, not connected to)
      await dev.addWifi('TOR-Test-Net', '12345678', connect: false);
      expect(dev.info!.wifi.saved.any((n) => n.ssid == 'TOR-Test-Net'), isTrue);
      print(
        'saved networks: ${dev.info!.wifi.saved.map((n) => n.ssid).toList()}',
      );
      final scan = await dev.scanWifi();
      print('controller sees ${scan.length} networks');
      expect(scan, isNotEmpty);
      await dev.removeWifi('TOR-Test-Net');
      expect(
        dev.info!.wifi.saved.any((n) => n.ssid == 'TOR-Test-Net'),
        isFalse,
      );
    });
  });

  testWidgets(
    'survives the USB port disappearing (reboots = replugging the cable)',
    (tester) async {
      Future<PumpDevice> waitUsb({SerialLink? notThis}) async {
        for (var i = 0; i < 80; i++) {
          await tester.runAsync(
            () => Future.delayed(const Duration(milliseconds: 250)),
          );
          final d = reg.devices.values
              .where((x) => x.hasUsb && !identical(x.usb, notThis))
              .firstOrNull;
          if (d != null) return d;
        }
        fail('controller did not come back on USB');
      }

      var dev = await waitUsb();
      for (var round = 1; round <= 3; round++) {
        final old = dev.usb;
        await tester.runAsync(() async {
          await dev.command('reboot');
          await Future.delayed(const Duration(seconds: 1));
        });
        dev = await waitUsb(notThis: old);
        await tester.runAsync(() async {
          await dev.command('status');
          print(
            'round $round: back on ${dev.usb!.path}, ULP alive=${dev.status!.ulpAlive}, '
            'main uptime ${dev.status!.mainUptimeMs} ms',
          );
        });
        expect(dev.status!.ulpAlive, isTrue);
      }

      await tester.runAsync(() async {
        await reg.close();
        await Future.delayed(const Duration(milliseconds: 300));
      });
    },
  );
}
