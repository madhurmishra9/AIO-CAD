// SPDX-License-Identifier: GPL-3.0-or-later
// On every screen, text stands out from what is behind it (WCAG AA), in the light and the dark theme.
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

import 'walk.dart';

void main() {
  final engineSkip = AiocadCore.instance == null;
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_walk'));
  tearDown(() => root.deleteSync(recursive: true));

  for (final brightness in Brightness.values) {
    testWidgets(brightness.name, (tester) async {
      await walkThrough(tester, root: root, size: const Size(1280, 800), brightness: brightness);
    }, skip: engineSkip, timeout: const Timeout(Duration(minutes: 15)));
  }
}
