// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:math';
import 'dart:typed_data';

import 'package:path/path.dart' as p;

/// An autosaved copy of a document with unsaved changes, left behind by a crash or a kill.
class RecoveryEntry {
  const RecoveryEntry({
    required this.key,
    required this.file,
    required this.title,
    required this.savedAt,
    this.originalPath,
  });

  /// Identifies the editing session that wrote it; the session keeps writing to the same key.
  final String key;
  final File file;
  final String title;
  final DateTime savedAt;

  /// The document's own file, or null for a document that was never saved.
  final String? originalPath;
}

/// Recovery files in app-private storage: `<key>.aiocad` (the document) and `<key>.json`
/// (what it belongs to). Written by autosave, removed on save, close and discard.
class RecoveryStore {
  RecoveryStore(this.dir);

  final Directory dir;

  static String newKey() {
    final r = Random.secure();
    final rand = List.generate(6, (_) => r.nextInt(256).toRadixString(16).padLeft(2, '0')).join();
    return '${DateTime.now().millisecondsSinceEpoch.toRadixString(36)}-$rand';
  }

  File _doc(String key) => File(p.join(dir.path, '$key.aiocad'));
  File _meta(String key) => File(p.join(dir.path, '$key.json'));

  /// Writes the document first, then its description, each through a temporary file and a
  /// rename, so a crash leaves either the previous copy or the new one.
  Future<void> write(String key, Uint8List bytes, {required String title, String? originalPath}) async {
    await dir.create(recursive: true);
    await _writeAtomically(_doc(key), bytes);
    final meta = jsonEncode({
      'title': title,
      'originalPath': originalPath,
      'savedAt': DateTime.now().millisecondsSinceEpoch,
    });
    await _writeAtomically(_meta(key), utf8.encode(meta));
  }

  Future<void> remove(String key) async {
    for (final f in [_meta(key), _doc(key)]) {
      try {
        await f.delete();
      } on PathNotFoundException {
        // Already gone.
      }
    }
  }

  /// Entries worth offering: those whose document was never saved, or whose file is older
  /// than the recovery copy. Stale ones are deleted. [openKeys] are sessions still open in
  /// this process, which are not crash leftovers.
  Future<List<RecoveryEntry>> pending({Set<String> openKeys = const {}}) async {
    if (!await dir.exists()) return const [];
    final out = <RecoveryEntry>[];
    await for (final e in dir.list()) {
      if (e is! File || p.extension(e.path) != '.json') continue;
      final key = p.basenameWithoutExtension(e.path);
      if (openKeys.contains(key)) continue;
      final entry = await _read(key);
      if (entry == null) {
        await remove(key);
        continue;
      }
      final original = entry.originalPath;
      if (original != null) {
        final f = File(original);
        if (await f.exists() && !(await f.lastModified()).isBefore(entry.savedAt)) {
          await remove(key);  // the document was saved after this copy
          continue;
        }
      }
      out.add(entry);
    }
    out.sort((a, b) => b.savedAt.compareTo(a.savedAt));
    return out;
  }

  Future<RecoveryEntry?> _read(String key) async {
    final doc = _doc(key);
    if (!await doc.exists()) return null;
    try {
      final json = jsonDecode(await _meta(key).readAsString());
      if (json is! Map) return null;
      final title = json['title'], original = json['originalPath'], at = json['savedAt'];
      if (title is! String || at is! int || (original != null && original is! String)) return null;
      return RecoveryEntry(
        key: key,
        file: doc,
        title: title,
        savedAt: DateTime.fromMillisecondsSinceEpoch(at),
        originalPath: original as String?,
      );
    } on FormatException {
      return null;
    } on FileSystemException {
      return null;
    }
  }

  static Future<void> _writeAtomically(File target, List<int> bytes) async {
    final tmp = File('${target.path}.tmp');
    await tmp.writeAsBytes(bytes, flush: true);
    await tmp.rename(target.path);
  }
}
