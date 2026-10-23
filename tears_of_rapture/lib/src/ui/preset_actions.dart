import 'dart:convert';
import 'dart:io';

import 'package:file_selector/file_selector.dart';
import 'package:flutter/material.dart';
import 'package:share_plus/share_plus.dart';

import '../device.dart';
import '../preset_store.dart';
import 'widgets.dart';

/// Preset actions shared by the main screen ("Пресеты" tab) and the preset bar
/// of a controller: import many files, export, apply, save.

bool get presetMobile => Platform.isAndroid || Platform.isIOS;

const presetTypes = [
  XTypeGroup(
    label: 'Пресет',
    extensions: ['json'],
    mimeTypes: ['application/json', 'text/plain', 'application/octet-stream'],
    uniformTypeIdentifiers: ['public.json', 'public.plain-text', 'public.data'],
  ),
];

/// Picks any number of .json files and adds the presets to the library.
/// Returns the names that were added.
Future<List<String>> importPresetFiles(BuildContext context) async {
  final files = await openFiles(
    acceptedTypeGroups: presetMobile
        ? const [XTypeGroup(label: 'Пресет')]
        : presetTypes,
  );
  if (files.isEmpty) return const [];
  final texts = <({String name, String text})>[];
  for (final f in files) {
    try {
      texts.add((name: f.name, text: await f.readAsString()));
    } catch (_) {
      texts.add((name: f.name, text: ''));
    }
  }
  final r = await PresetStore.importTexts(texts);
  if (context.mounted) {
    final msg = [
      if (r.added.isNotEmpty) 'Добавлено: ${r.added.join(', ')}',
      if (r.skipped.isNotEmpty) 'Пропущено: ${r.skipped.join('; ')}',
    ].join('. ');
    r.skipped.isEmpty ? showInfo(context, msg) : showError(context, msg);
  }
  return r.added;
}

/// One preset: a file; several: a folder (desktop) or the share sheet (phone).
Future<void> exportPresets(
  BuildContext context,
  List<SavedPreset> which,
) async {
  if (which.isEmpty) return;
  try {
    if (presetMobile) {
      await SharePlus.instance.share(
        ShareParams(
          files: [
            for (final p in which)
              XFile(p.file.path, mimeType: 'application/json'),
          ],
          fileNameOverrides: [for (final p in which) '${p.name}.json'],
          subject: which.length == 1
              ? which.first.name
              : 'Пресеты (${which.length})',
        ),
      );
      return;
    }
    if (which.length == 1) {
      final loc = await getSaveLocation(
        suggestedName: '${which.first.name}.json',
        acceptedTypeGroups: presetTypes,
      );
      if (loc == null) return;
      await which.first.file.copy(loc.path);
      if (context.mounted) showInfo(context, 'Сохранено: ${loc.path}');
      return;
    }
    final dir = await getDirectoryPath(confirmButtonText: 'Сохранить сюда');
    if (dir == null) return;
    for (final p in which) {
      await p.file.copy('$dir/${p.file.uri.pathSegments.last}');
    }
    if (context.mounted) {
      showInfo(context, 'Сохранено ${which.length} файлов в $dir');
    }
  } catch (e) {
    if (context.mounted) showError(context, e);
  }
}

/// Last preset of each board before a preset was applied ("Вернуть предыдущий").
final presetUndo = <String, Map<String, dynamic>>{};

/// Puts a library preset onto the board (the board checks it as a whole).
Future<bool> applyPreset(
  BuildContext context,
  PumpDevice d,
  SavedPreset p,
) async {
  try {
    final j = await PresetStore.load(p);
    if (d.preset != null) {
      presetUndo[d.id] =
          jsonDecode(jsonEncode(d.preset)) as Map<String, dynamic>;
    }
    await d.setPreset({...j, 'name': p.name});
    if (context.mounted) showInfo(context, '«${p.name}» работает на ${d.name}');
    return true;
  } catch (e) {
    if (context.mounted) showError(context, '${d.name}: $e');
    return false;
  }
}

Future<String?> askPresetName(
  BuildContext context,
  String initial, {
  String title = 'Сохранить как',
}) {
  final ctl = TextEditingController(text: initial);
  return showDialog<String>(
    context: context,
    builder: (ctx) => AlertDialog(
      title: Text(title),
      content: TextField(
        controller: ctl,
        autofocus: true,
        decoration: const InputDecoration(labelText: 'Название'),
        onSubmitted: (v) => Navigator.pop(ctx, v),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(ctx),
          child: const Text('Отмена'),
        ),
        FilledButton(
          onPressed: () => Navigator.pop(ctx, ctl.text),
          child: const Text('Сохранить'),
        ),
      ],
    ),
  );
}
