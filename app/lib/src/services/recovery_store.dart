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
    this.unfinished = false,
  });

  /// Identifies the editing session that wrote it; the session keeps writing to the same key.
  final String key;
  final File file;
  final String title;
  final DateTime savedAt;

  /// The document's own file, or null for a document that was never saved.
  final String? originalPath;

  /// The app ended while it built this document's solids. That may happen again, so it is opened
  /// with nothing built.
  final bool unfinished;
}

/// Recovery files in app-private storage: `<key>.aiocad` (the document) and `<key>.json`
/// (what it belongs to). Written by autosave, removed on save, close and discard.
///
/// While a document is open, `<key>.owner` says what it is, and the engine keeps
/// `<key>.building` while it builds solids ([buildGuard]). One that is still there at the next
/// start tells that building them ended the app.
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
  File _owner(String key) => File(p.join(dir.path, '$key.owner'));
  File _building(String key) => File(p.join(dir.path, '$key.building'));

  /// Says which document the session [key] has open, and returns the file for the engine to keep
  /// while it builds that document's solids. Call it again when the title or path changes.
  String buildGuard(String key, {required String title, String? originalPath}) {
    dir.createSync(recursive: true);
    _owner(key).writeAsStringSync(jsonEncode({'title': title, 'originalPath': originalPath}));
    return _building(key).path;
  }

  /// The session is over, or what it left behind isn't wanted: nothing of it stays.
  Future<void> forget(String key) async {
    await remove(key);
    await _delete([_building(key), _owner(key)]);
  }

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

  /// Removes the autosaved copy.
  Future<void> remove(String key) => _delete([_meta(key), _doc(key)]);

  static Future<void> _delete(List<File> files) async {
    for (final f in files) {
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
      if (e is File && p.extension(e.path) == '.owner') {
        final key = p.basenameWithoutExtension(e.path);
        if (openKeys.contains(key)) continue;
        final entry = await _unfinished(key);
        if (entry != null) {
          out.add(entry);
        } else if (DateTime.now().difference(await e.lastModified()).inDays > 30) {
          await _delete([_building(key), e]); // not at once: another running app may have it open
        }
        continue;
      }
      if (e is! File || p.extension(e.path) != '.json') continue;
      final key = p.basenameWithoutExtension(e.path);
      if (openKeys.contains(key) || await _unfinished(key) != null) continue;
      final entry = await _read(key);
      if (entry == null) {
        await remove(key);
        continue;
      }
      final original = entry.originalPath;
      if (original != null) {
        final f = File(original);
        if (await f.exists() && !(await f.lastModified()).isBefore(entry.savedAt)) {
          await remove(key); // the document was saved after this copy
          continue;
        }
      }
      out.add(entry);
    }
    out.sort((a, b) => b.savedAt.compareTo(a.savedAt));
    return out;
  }

  /// What the session [key] left behind if the app ended while it built its solids: the document
  /// as it was then, else its autosaved copy, else its own file.
  Future<RecoveryEntry?> _unfinished(String key) async {
    try {
      final building = _building(key);
      if (!await building.exists()) return null;
      final json = jsonDecode(await _owner(key).readAsString());
      if (json is! Map) return null;
      final title = json['title'], original = json['originalPath'];
      if (title is! String || (original != null && original is! String)) return null;
      final at = await building.lastModified();
      final own = original == null ? null : File(original as String);
      final ownExists = own != null && await own.exists();
      if (ownExists && (await own.lastModified()).isAfter(at)) return null; // saved since
      final autosaved = _doc(key);
      final file = await building.length() > 0
          ? building
          : await autosaved.exists()
          ? autosaved
          : own;
      if (file == null || (file == own && !ownExists)) return null;
      return RecoveryEntry(key: key, file: file, title: title, savedAt: at, originalPath: own?.path, unfinished: true);
    } on FormatException {
      return null;
    } on FileSystemException {
      return null;
    }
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
