// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:path/path.dart' as p;
import 'package:shared_preferences/shared_preferences.dart';

class RecentFile {
  const RecentFile({required this.path, required this.name, required this.openedAt});
  final String path;
  final String name;
  final DateTime openedAt;

  Map<String, Object> toJson() => {'path': path, 'name': name, 'openedAt': openedAt.millisecondsSinceEpoch};

  static RecentFile? fromJson(Object? json) {
    if (json is! Map) return null;
    final path = json['path'], name = json['name'], at = json['openedAt'];
    if (path is! String || name is! String || at is! int) return null;
    return RecentFile(path: path, name: name, openedAt: DateTime.fromMillisecondsSinceEpoch(at));
  }
}

/// Recently opened or saved documents (path, name, date), newest first. Thumbnails are G18.
class RecentFiles {
  RecentFiles(this._prefs);

  static const _key = 'recent_files';
  static const maxEntries = 10;
  final SharedPreferences _prefs;

  /// Entries whose file still exists.
  List<RecentFile> load() {
    final raw = _prefs.getStringList(_key) ?? const [];
    final out = <RecentFile>[];
    for (final s in raw) {
      try {
        final f = RecentFile.fromJson(jsonDecode(s));
        if (f != null && File(f.path).existsSync()) out.add(f);
      } on FormatException {
        // A corrupt entry is dropped.
      }
    }
    return out;
  }

  Future<void> add(String path, {DateTime? at}) async {
    final entries = load().where((f) => f.path != path).toList()
      ..insert(0, RecentFile(path: path, name: p.basenameWithoutExtension(path), openedAt: at ?? DateTime.now()));
    await _save(entries.take(maxEntries).toList());
  }

  Future<void> remove(String path) => _save(load().where((f) => f.path != path).toList());

  Future<void> _save(List<RecentFile> entries) =>
      _prefs.setStringList(_key, [for (final f in entries) jsonEncode(f.toJson())]);
}
