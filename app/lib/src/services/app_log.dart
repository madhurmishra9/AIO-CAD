// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';
import 'package:path/path.dart' as p;

/// What happened in this session and, after a crash, in the one before: versions, the parts of the app that
/// were used, and errors. It stays on the device; the user can read it, and send it to whom they like.
///
/// Three files in [dir]: `session.log`; `crash.log`, which the engine writes while the process ends; and
/// `report.log`, both of them from a session that crashed, until the user dismisses it.
class AppLog {
  AppLog(this.dir, {this.hidden = const {}});

  final Directory dir;

  /// Folders whose names may say who the user is, and what stands for them in the log.
  final Map<String, String> hidden;

  static const _maxBytes = 256 * 1024;
  int _size = 0;
  final _repeats = <String, int>{};

  File get _session => File(p.join(dir.path, 'session.log'));
  File get _crash => File(p.join(dir.path, 'crash.log'));
  File get _report => File(p.join(dir.path, 'report.log'));

  /// Keeps what a crash left, and begins this session's log. A log that can't be written is no reason not to start.
  void start(String about, AiocadCore? core) {
    try {
      dir.createSync(recursive: true);
      if (_crash.existsSync()) {
        final before = _session.existsSync() ? _session.readAsStringSync() : '';
        _report.writeAsStringSync(_clean('$before${_crash.readAsStringSync()}'), flush: true);
        _crash.deleteSync();
      }
      _session.writeAsStringSync('');
      add(about);
      core?.startCrashLog(_crash.path);
    } on Object catch (e) {
      debugPrint('no log: $e');
    }
  }

  /// What the session before this one left when it crashed, or null.
  String? get report {
    try {
      return _report.existsSync() ? _report.readAsStringSync() : null;
    } on Object {
      return null;
    }
  }

  void dismissReport() {
    try {
      _report.deleteSync();
    } on FileSystemException {
      // It is gone already.
    }
  }

  String get session {
    try {
      return _session.readAsStringSync();
    } on Object {
      return '';
    }
  }

  void add(String line) {
    if (_size > _maxBytes) return;
    final now = DateTime.now().toUtc().toIso8601String().substring(0, 19);
    final text = '$now ${_clean(line)}\n';
    _size += text.length;
    try {
      _session.writeAsStringSync(text, mode: FileMode.append, flush: true); // the process may end at any time
    } on FileSystemException {
      // Full or read-only: the app goes on without a log.
    }
  }

  /// An error nobody handled. The same one again and again is written three times.
  void error(Object error, StackTrace? stack) {
    final what = 'ERROR ${error.toString().split('\n').take(6).join('\n  ')}';
    final n = _repeats.update(what, (n) => n + 1, ifAbsent: () => 1);
    if (n > 3) return;
    add([what, ...'${stack ?? ''}'.trim().split('\n').take(24).map((l) => '  $l')].join('\n').trimRight());
  }

  String _clean(String text) {
    var out = text;
    for (final MapEntry(:key, :value) in hidden.entries) {
      if (key.length > 3) out = out.replaceAll(key, value);
    }
    return out;
  }
}
