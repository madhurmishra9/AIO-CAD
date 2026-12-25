// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:path/path.dart' as p;
import 'package:path_provider/path_provider.dart';
import 'package:shared_preferences/shared_preferences.dart';

import '../version.dart';
import 'app_log.dart';
import 'file_dialogs.dart';
import 'recent_files.dart';
import 'recovery_store.dart';
import 'updates.dart';

/// Everything the app gets from the platform, built once at start-up. Tests build their own
/// (temporary folders, fake dialogs, short autosave interval).
class AppServices {
  AppServices({
    required this.core,
    required this.recent,
    required this.recovery,
    required this.dialogs,
    required this.documentsDir,
    required this.log,
    required this.updates,
    this.autosaveInterval = const Duration(seconds: 30),
  });

  static Future<AppServices> create() async {
    final prefs = await SharedPreferences.getInstance();
    final support = await getApplicationSupportDirectory();
    const dialogs = PlatformFileDialogs();
    final documents = await _documentsDir(dialogs.savesInAppStorage, support);
    final home = Platform.environment[Platform.isWindows ? 'USERPROFILE' : 'HOME'];
    return AppServices(
      core: AiocadCore.instance,
      recent: RecentFiles(prefs),
      recovery: RecoveryStore(Directory(p.join(support.path, 'recovery'))),
      dialogs: dialogs,
      documentsDir: documents,
      log: AppLog(
        Directory(p.join(support.path, 'log')),
        hidden: {documents.path: '<documents>', support.path: '<app>', ?home: '~'},
      ),
      updates: UpdateChecker(prefs, version: appVersion),
    );
  }

  /// Phones and tablets keep documents in the app's Documents folder. Desktops don't use it, and
  /// on Linux it needs XDG user directories, which minimal systems lack, so they get a folder
  /// under app support. So does any platform where the lookup fails.
  static Future<Directory> _documentsDir(bool appStorage, Directory support) async {
    if (appStorage) {
      try {
        return await getApplicationDocumentsDirectory();
      } on MissingPlatformDirectoryException {
        // fall through
      }
    }
    return Directory(p.join(support.path, 'documents'));
  }

  /// The engine, or null if it failed to load ([AiocadCore.loadError] says why).
  final AiocadCore? core;
  final RecentFiles recent;
  final RecoveryStore recovery;
  final FileDialogs dialogs;
  final AppLog log;
  final UpdateChecker updates;

  /// Where phones and tablets keep documents ([FileDialogs.savesInAppStorage]). On iOS this is
  /// the app's Documents folder, which the Files app shows.
  final Directory documentsDir;

  /// Autosave period for documents with unsaved changes (acceptance test 5: ≤ 30 s of work lost).
  final Duration autosaveInterval;
}
