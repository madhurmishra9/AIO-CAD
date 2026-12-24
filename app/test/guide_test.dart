// SPDX-License-Identifier: GPL-3.0-or-later
// The guide says what the app says: every word in bold is one the app shows, every short name works in the
// command line, and every link leads somewhere.
import 'dart:convert';
import 'dart:io';

import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/src/draft/draft_controller.dart' show toolAliases;
import 'package:aio_cad/src/ui/guide_ui.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

import 'pumps.dart';

/// Bold for its own sake: not words of the app.
const _emphasis = {
  'Tap or click.', 'Type.', 'Your documents', 'No tracking.', 'The log', 'The check for new versions', 'Permissions:', //
  'PDF', 'DXF', 'DWG', 'SVG', 'PNG', 'STEP', 'IGES', 'STL', 'OBJ', 'glTF',
};

/// Typed in the guide, but not the name of a tool.
const _notTools = {'wall'};

void main() {
  String source(String page) => File('assets/guide/$page.md').readAsStringSync();

  test('all pages are there, and all are in the list', () {
    final files = {for (final f in Directory('assets/guide').listSync()) f.uri.pathSegments.last};
    expect(files, {for (final p in guidePages) '$p.md'});
    for (final page in guidePages) {
      final blocks = parseGuide(source(page));
      expect(blocks.first.kind, MdKind.title, reason: page);
      expect(blocks.where((b) => b.kind == MdKind.title), hasLength(1), reason: page);
    }
  });

  test('its words are those of the app', () {
    final words = <String>{};
    final arb = jsonDecode(File('lib/l10n/app_en.arb').readAsStringSync()) as Map<String, dynamic>;
    for (final MapEntry(:key, :value) in arb.entries) {
      if (key.startsWith('@') || value is! String) continue;
      words.add(value);
      words
        ..add(value.split(':').first) // "Units: {units}"
        ..add(value.split(' {').first); // "DOF {n}"
    }
    final unknown = <String>[];
    for (final page in guidePages) {
      for (final block in parseGuide(source(page))) {
        for (final p in parseLine(block.text)) {
          if (p.bold && !words.contains(p.text) && !_emphasis.contains(p.text)) unknown.add('$page: ${p.text}');
          if (p.code && RegExp(r'^[a-z]+$').hasMatch(p.text) && !toolAliases.containsKey(p.text) && !_notTools.contains(p.text)) {
            unknown.add('$page: `${p.text}`');
          }
          if (p.link case final link?) {
            final ok = link.startsWith('https://github.com/madhurmishra9/aio-cad') || guidePages.contains(link.replaceAll('.md', ''));
            if (!ok) unknown.add('$page: $link');
          }
          if (!p.bold && !p.code && (p.text.contains('**') || p.text.contains('`') || p.text.contains(']('))) {
            unknown.add('$page: not understood: ${p.text}');
          }
        }
      }
    }
    expect(unknown, isEmpty);
  });

  testWidgets('every page opens, on a small phone with large text, and links lead on', (tester) async {
    tester.view.physicalSize = const Size(320, 640);
    tester.view.devicePixelRatio = 1;
    tester.platformDispatcher.textScaleFactorTestValue = 2;
    addTearDown(tester.view.reset);
    addTearDown(tester.platformDispatcher.clearTextScaleFactorTestValue);
    await tester.pumpWidget(
      const MaterialApp(
        localizationsDelegates: AppLocalizations.localizationsDelegates,
        supportedLocales: AppLocalizations.supportedLocales,
        home: GuideScreen(),
      ),
    );
    await settle(tester);
    for (final page in guidePages) {
      final row = find.byKey(Key('guide-$page'));
      await tester.scrollUntilVisible(row, 100, scrollable: find.byType(Scrollable).first);
      await tabs(tester);
      await tester.tap(row);
      await settle(tester);
      expect(find.byKey(Key('guide-text-$page')), findsOneWidget);
      expect(tester.takeException(), isNull, reason: page);
      await tester.pageBack();
      await settle(tester);
      await tester.pump(const Duration(seconds: 1)); // the page has slid away
    }
    await tester.scrollUntilVisible(find.byKey(const Key('guide-start')), -100, scrollable: find.byType(Scrollable).first);
    await tabs(tester);
    await tester.tap(find.byKey(const Key('guide-start')));
    await settle(tester);
    final link = find.textContaining('drawing sheet', findRichText: true).last;
    await tester.ensureVisible(link);
    await tabs(tester);
    await tester.tapOnText(find.textRange.ofSubstring('drawing sheet'));
    await settle(tester);
    expect(find.byKey(const Key('guide-text-sheets')), findsOneWidget);
  });
}
