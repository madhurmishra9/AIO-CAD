// SPDX-License-Identifier: GPL-3.0-or-later
// On every screen, what can be tapped has a name and is large enough, and nothing overflows: on a small phone
// with text at twice its size, and on a tablet.
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;

import 'walk.dart';

void main() {
  final engineSkip = AiocadCore.instance == null;
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_walk'));
  tearDown(() => root.deleteSync(recursive: true));

  setUpAll(() async {
    // The tests' own font has letters as wide as they are high, which says nothing about real text.
    final fonts = p.join(Platform.environment['FLUTTER_ROOT']!, 'bin', 'cache', 'artifacts', 'material_fonts');
    final loader = FontLoader('Roboto');
    for (final f in ['Roboto-Regular.ttf', 'Roboto-Medium.ttf', 'Roboto-Bold.ttf']) {
      loader.addFont(File(p.join(fonts, f)).readAsBytes().then(ByteData.sublistView));
    }
    await loader.load();
  });

  testWidgets('a small phone, text at twice its size', (tester) async {
    await walkThrough(tester, root: root, size: const Size(320, 640), tapSize: 48, text: 2);
  }, skip: engineSkip, timeout: const Timeout(Duration(minutes: 15)));

  testWidgets('a tablet', (tester) async {
    await walkThrough(tester, root: root, size: const Size(820, 1180), tapSize: 48);
  }, skip: engineSkip, timeout: const Timeout(Duration(minutes: 15)));
}
