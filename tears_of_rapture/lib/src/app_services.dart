import 'programs/library.dart';
import 'registry.dart';

/// App-wide objects for screens deep in the tree (set once in main()).
class AppServices {
  static DeviceRegistry? registry;
  static ProgramLibrary? library;
}
