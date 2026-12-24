// SPDX-License-Identifier: GPL-3.0-or-later
// Waiting for the app and the engine in widget tests.
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

Finder fieldWithText(String text) => find.byWidgetPredicate((w) => w is EditableText && w.controller.text == text);

/// Lets engine jobs and native callbacks (real threads) finish, then rebuilds.
/// A tab change animates for longer than [settle] pumps.
Future<void> tabs(WidgetTester tester) async {
  for (var i = 0; i < 8; i++) {
    await tester.pump(const Duration(milliseconds: 60));
  }
  await settle(tester);
}

/// Pumps until [done] holds (engine jobs and file I/O finish in real time), failing after [timeout].
Future<void> settleUntil(
  WidgetTester tester,
  bool Function() done,
  String what, {
  Duration timeout = const Duration(seconds: 20),
}) async {
  final end = DateTime.now().add(timeout);
  while (!done()) {
    if (DateTime.now().isAfter(end)) fail('timed out waiting for $what');
    await settle(tester);
  }
  await settle(tester);
}

Future<void> settle(WidgetTester tester) async {
  for (var i = 0; i < 5; i++) {
    await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
    await tester.pump(const Duration(milliseconds: 50));
  }
}
