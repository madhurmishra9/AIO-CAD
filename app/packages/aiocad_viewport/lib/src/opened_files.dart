// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:flutter/services.dart';

/// A file the OS or another app asked AIO-CAD to open: Android "Open with", or a document opened
/// from Files (iOS) or Finder (macOS).
class OpenedFile {
  const OpenedFile({required this.name, this.path, this.isCopy = false, this.error});

  /// Its name as the user knows it, with the extension.
  final String name;

  /// Where it can be read; null if it couldn't be copied ([error] says why).
  final String? path;

  /// True if [path] is a private copy (Android, iOS) to delete once read, false if it is the
  /// user's file (macOS), which saving writes back to.
  final bool isCopy;

  final String? error;
}

/// Delivers [OpenedFile]s from the platform (the `opened_files` channel). Linux and Windows have
/// no handler: there, files come on the command line.
abstract final class OpenedFiles {
  static const MethodChannel _channel = MethodChannel('io.github.madhurmishra9.aiocad/opened_files');

  /// Calls [open] for each file already waiting (the one that launched the app) and for each that
  /// arrives later, one at a time.
  static Future<void> listen(Future<void> Function(OpenedFile file) open) async {
    var busy = Future<void>.value();
    Future<void> take() async {
      final List<Object?> entries;
      try {
        entries = await _channel.invokeListMethod<Object?>('take') ?? const [];
      } on MissingPluginException {
        return;
      }
      for (final e in entries) {
        final file = parse(e);
        if (file != null) busy = busy.then((_) => open(file));
      }
      await busy;
    }

    _channel.setMethodCallHandler((call) async {
      if (call.method == 'available') await take();
    });
    await take();
  }

  /// One entry from the platform, or null if it is malformed.
  static OpenedFile? parse(Object? entry) {
    if (entry is! Map) return null;
    final name = entry['name'], path = entry['path'], error = entry['error'];
    if (name is! String) return null;
    if (path is! String) return OpenedFile(name: name, error: error is String ? error : 'no data');
    return OpenedFile(name: name, path: path, isCopy: entry['copy'] == true);
  }
}
