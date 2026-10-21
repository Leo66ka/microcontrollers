import 'package:flutter/material.dart';

import 'src/app_services.dart';
import 'src/programs/library.dart';
import 'src/programs/toolchain.dart';
import 'src/registry.dart';
import 'src/ui/home_page.dart';

void main() {
  WidgetsFlutterBinding.ensureInitialized();
  final registry = DeviceRegistry()..start();
  final toolchain = Toolchain()..load();
  final library = ProgramLibrary(toolchain)..load();
  AppServices.registry = registry;
  AppServices.library = library;
  runApp(TearsOfRaptureApp(registry: registry, library: library));
}

class TearsOfRaptureApp extends StatelessWidget {
  const TearsOfRaptureApp({
    super.key,
    required this.registry,
    required this.library,
  });

  final DeviceRegistry registry;
  final ProgramLibrary library;

  @override
  Widget build(BuildContext context) {
    const seed = Color(0xFF00B4D8); // water blue
    return MaterialApp(
      title: 'Tears Of Rapture',
      debugShowCheckedModeBanner: false,
      themeMode: ThemeMode.system,
      theme: ThemeData(
        colorSchemeSeed: seed,
        brightness: Brightness.light,
        useMaterial3: true,
      ),
      darkTheme: ThemeData(
        colorSchemeSeed: seed,
        brightness: Brightness.dark,
        useMaterial3: true,
      ),
      home: HomePage(registry: registry, library: library),
    );
  }
}
