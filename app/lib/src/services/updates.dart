// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// Whether this build may look for new versions itself. Off (`--dart-define=AIOCAD_UPDATE_CHECK=false`) in
/// builds for stores, which do that.
const offersUpdateCheck = bool.fromEnvironment('AIOCAD_UPDATE_CHECK', defaultValue: true);

/// Asks GitHub, at most once a day and only if the user switched it on, which release is the latest. This is
/// the only thing in the app that uses the network. Nothing about the user, the device or this copy is sent.
class UpdateChecker extends ChangeNotifier {
  UpdateChecker(this._prefs, {required this.version, this.fetch = _fetch, DateTime Function()? now}) : _now = now ?? DateTime.now;

  static const _on = 'update_check', _last = 'update_check_last', _found = 'update_check_found', _skip = 'update_check_skip';
  static final latestRelease = Uri.https('api.github.com', '/repos/madhurmishra9/aio-cad/releases/latest');

  final SharedPreferences _prefs;
  final String version;
  final Future<String> Function(Uri) fetch;
  final DateTime Function() _now;

  bool get on => offersUpdateCheck && (_prefs.getBool(_on) ?? false);

  Future<void> setOn(bool value) async {
    await _prefs.setBool(_on, value);
    if (!value) {
      await _prefs.remove(_last);
      await _prefs.remove(_found);
    }
    notifyListeners();
  }

  /// A newer version that was found, which the user hasn't waved away.
  String? get available {
    final found = _prefs.getString(_found);
    return on && found != null && isNewer(found, version) && found != _prefs.getString(_skip) ? found : null;
  }

  Future<void> dismiss() async {
    if (available case final v?) await _prefs.setString(_skip, v);
    notifyListeners();
  }

  /// Once a day at most. A check that fails is silent: without a network there is nothing to say.
  Future<void> checkDaily() async {
    if (!on) return;
    final last = _prefs.getInt(_last) ?? 0, now = _now().millisecondsSinceEpoch;
    if (now >= last && now - last < const Duration(days: 1).inMilliseconds) return;
    try {
      await check();
    } on Object {
      // Another day.
    }
  }

  /// Now, as the user asked. The newer version, or null if this is the latest. Throws if it can't be found out.
  Future<String?> check() async {
    final answer = jsonDecode(await fetch(latestRelease));
    final tag = answer is Map ? answer['tag_name'] : null;
    final m = tag is String ? RegExp(r'^v?(\d{1,6}\.\d{1,6}\.\d{1,6})$').firstMatch(tag) : null;
    if (m == null) throw const FormatException('no version in the answer');
    await _prefs.setInt(_last, _now().millisecondsSinceEpoch);
    await _prefs.setString(_found, m[1]!);
    await _prefs.remove(_skip);
    notifyListeners();
    return isNewer(m[1]!, version) ? m[1] : null;
  }

  static bool isNewer(String a, String b) {
    final x = a.split('.').map(int.parse).toList(), y = b.split('.').map(int.parse).toList();
    for (var i = 0; i < 3; i++) {
      if (x[i] != y[i]) return x[i] > y[i];
    }
    return false;
  }

  static Future<String> _fetch(Uri url) async {
    final client = HttpClient()
      ..connectionTimeout = const Duration(seconds: 10)
      ..userAgent = 'AIO-CAD';
    try {
      final request = await client.getUrl(url);
      request.headers.set(HttpHeaders.acceptHeader, 'application/vnd.github+json');
      final response = await request.close().timeout(const Duration(seconds: 15));
      if (response.statusCode != HttpStatus.ok) throw HttpException('status ${response.statusCode}');
      final body = <int>[];
      await for (final part in response.timeout(const Duration(seconds: 15))) {
        body.addAll(part);
        if (body.length > 1 << 20) throw const HttpException('too long an answer');
      }
      return utf8.decode(body);
    } finally {
      client.close(force: true);
    }
  }
}
