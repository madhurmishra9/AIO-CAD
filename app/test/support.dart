// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the widget tests and the integration tests: app services backed by temporary
// folders, in-memory preferences and file dialogs that need no user.
import 'dart:io';
import 'dart:typed_data';

import 'package:aio_cad/src/services/app_log.dart';
import 'package:aio_cad/src/services/app_services.dart';
import 'package:aio_cad/src/services/file_dialogs.dart';
import 'package:aio_cad/src/services/recent_files.dart';
import 'package:aio_cad/src/services/recovery_store.dart';
import 'package:aio_cad/src/services/updates.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:path/path.dart' as p;
import 'package:shared_preferences/shared_preferences.dart';

/// Answers file dialogs from fields the test sets.
class FakeFileDialogs implements FileDialogs {
  FakeFileDialogs({this.savesInAppStorage = false});

  @override
  final bool savesInAppStorage;

  /// What the next "Open" picks (null: cancelled).
  PickedDocument? nextPick;

  /// Where the next "Save as" writes (null: cancelled).
  String? nextSavePath;

  final exported = <String, Uint8List>{};

  @override
  Future<PickedDocument?> pickDocument() async => nextPick;

  /// The 3D file picked next (null: cancelled).
  PickedDocument? nextModel;

  @override
  Future<PickedDocument?> pickModel() async => nextModel;

  /// The picture picked next (null: cancelled).
  PickedDocument? nextPicture;

  @override
  Future<PickedDocument?> pickPicture() async => nextPicture;

  /// The font picked next (null: cancelled).
  PickedDocument? nextFont;

  @override
  Future<PickedDocument?> pickFont() async => nextFont;

  @override
  bool exportsBeside = true;

  @override
  Future<String?> saveAs(String suggestedName, Uint8List bytes) async {
    final path = nextSavePath;
    if (path == null) return null;
    await File(path).writeAsBytes(bytes, flush: true);
    return path;
  }

  @override
  Future<bool> exportCopy(String suggestedName, Uint8List bytes) async {
    exported[suggestedName] = bytes;
    return true;
  }

  @override
  Future<bool> exportFile(String fileName, Uint8List bytes, {Map<String, Uint8List> beside = const {}}) async {
    exported
      ..[fileName] = bytes
      ..addAll(beside);
    return true;
  }
}

/// The entity whose property is a size of a body made by the Box tool: a dimension of its sketch
/// for `width` and `depth`, its extrude for `height`. The property is `length`.
int boxPart(AiocadDocument doc, int body, String size) {
  final extrude = doc.steps.firstWhere((id) => doc.entityType(id) == 'extrude' && doc.getRef(id, 'body').id == body);
  if (size == 'height') return extrude;
  final sketch = doc.getRef(extrude, 'sketch').id;
  return doc
      .list('dimension')
      .firstWhere(
        (id) => doc.getRef(id, 'owner').id == sketch && doc.getNumber(id, 'rotation') == (size == 'depth' ? 90 : 0),
      );
}

double boxSize(AiocadDocument doc, int body, String size) => doc.getNumber(boxPart(doc, body, size), 'length');

/// A temporary root with `recovery/` and `documents/`. Reuse [root] to "restart" the app.
Future<AppServices> testServices({
  required Directory root,
  AiocadCore? core,
  bool useCore = true,
  FakeFileDialogs? dialogs,
  Duration autosaveInterval = const Duration(seconds: 30),
  bool resetPreferences = true,
  Future<String> Function(Uri)? fetch,
}) async {
  if (resetPreferences) SharedPreferences.setMockInitialValues({});
  final prefs = await SharedPreferences.getInstance();
  return AppServices(
    core: useCore ? (core ?? AiocadCore.instance) : null,
    recent: RecentFiles(prefs),
    recovery: RecoveryStore(Directory(p.join(root.path, 'recovery'))),
    dialogs: dialogs ?? FakeFileDialogs(),
    documentsDir: Directory(p.join(root.path, 'documents')),
    autosaveInterval: autosaveInterval,
    log: AppLog(Directory(p.join(root.path, 'log')))..start('test', null),
    updates: UpdateChecker(prefs, version: '1.0.0', fetch: fetch ?? (_) async => throw const SocketException('none')),
  );
}
