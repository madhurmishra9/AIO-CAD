// SPDX-License-Identifier: GPL-3.0-or-later
// The log with its crash note, and the check for new versions (M8).
import 'dart:io';

import 'package:aio_cad/src/app.dart';
import 'package:aio_cad/src/services/app_log.dart';
import 'package:aio_cad/src/services/updates.dart';
import 'package:aio_cad/src/ui/about_screen.dart';
import 'package:aio_cad/src/version.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;
import 'package:shared_preferences/shared_preferences.dart';

import 'pumps.dart';
import 'support.dart';

void main() {
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_services'));
  tearDown(() => root.deleteSync(recursive: true));

  test('the version is the same everywhere', () {
    expect(File('pubspec.yaml').readAsStringSync(), contains(RegExp('^version: $appVersion\\+\\d+\$', multiLine: true)));
    expect(File('../core/CMakeLists.txt').readAsStringSync(), contains('project(aiocad_core VERSION $appVersion '));
    if (AiocadCore.instance case final core?) expect(core.version, appVersion);
  });

  test('a crash leaves a report of its session, without the names of folders', () {
    final dir = Directory(p.join(root.path, 'log'));
    final home = p.join(root.path, 'maria');
    final first = AppLog(dir, hidden: {home: '~'})..start('AIO-CAD 1', null);
    first
      ..add('tool wall')
      ..error('cannot read $home/plan.dxf', StackTrace.fromString('#0 here\n#1 there'));
    expect(first.report, isNull);
    // What the engine writes as the process ends.
    File(p.join(dir.path, 'crash.log')).writeAsStringSync('CRASH SIGSEGV\n  libaiocad_core.so + 0x10\n');

    final second = AppLog(dir)..start('AIO-CAD 1', null);
    expect(second.report, allOf(contains('tool wall'), contains('cannot read ~/plan.dxf'), contains('#1 there'), contains('CRASH SIGSEGV')));
    expect(second.report, isNot(contains('maria')));
    expect(second.session, isNot(contains('tool wall')));
    // It stays until it is dismissed.
    final third = AppLog(dir)..start('AIO-CAD 1', null);
    expect(third.report, contains('CRASH'));
    third.dismissReport();
    expect((AppLog(dir)..start('AIO-CAD 1', null)).report, isNull);
  });

  test('the same error again and again fills nothing', () {
    final log = AppLog(Directory(p.join(root.path, 'log')))..start('x', null);
    for (var i = 0; i < 100; i++) {
      log.error('again', null);
    }
    expect('ERROR again'.allMatches(log.session), hasLength(3));
    for (var i = 0; i < 20000; i++) {
      log.add('a line of some length, over and over');
    }
    expect(log.session.length, lessThan(300 * 1024));
  });

  test('a log that cannot be written stops nothing', () {
    File(p.join(root.path, 'log')).writeAsStringSync('in the way');
    final log = AppLog(Directory(p.join(root.path, 'log')))..start('x', null);
    log.add('y');
    expect(log.session, '');
    expect(log.report, isNull);
  });

  group('updates', () {
    var asked = <Uri>[];
    var answer = '{"tag_name": "v1.10.0"}';
    var now = DateTime(2027);
    late UpdateChecker u;
    setUp(() async {
      SharedPreferences.setMockInitialValues({});
      asked = [];
      answer = '{"tag_name": "v1.10.0"}';
      now = DateTime(2027);
      u = UpdateChecker(
        await SharedPreferences.getInstance(),
        version: '1.9.3',
        fetch: (url) async {
          asked.add(url);
          return answer;
        },
        now: () => now,
      );
    });

    test('nothing is asked until it is switched on, then once a day', () async {
      await u.checkDaily();
      expect(asked, isEmpty);
      expect(u.available, isNull);
      await u.setOn(true);
      await u.checkDaily();
      expect(asked.single.host, 'api.github.com');
      expect(u.available, '1.10.0');
      now = now.add(const Duration(hours: 23));
      await u.checkDaily();
      expect(asked, hasLength(1));
      now = now.add(const Duration(hours: 2));
      await u.checkDaily();
      expect(asked, hasLength(2));
      await u.dismiss();
      expect(u.available, isNull);
      await u.setOn(false);
      now = now.add(const Duration(days: 3));
      await u.checkDaily();
      expect(asked, hasLength(2));
    });

    test('answers', () async {
      expect(await u.check(), '1.10.0');
      answer = '{"tag_name": "v1.9.3"}';
      expect(await u.check(), isNull);
      answer = '{"tag_name": "1.9.2"}';
      expect(await u.check(), isNull);
      for (final bad in ['', '[]', '{}', '{"tag_name": 3}', '{"tag_name": "nightly"}', '{"tag_name": "v2.0.0-rc1"}']) {
        answer = bad;
        await expectLater(u.check(), throwsFormatException, reason: bad);
      }
      expect(UpdateChecker.isNewer('2.0.0', '1.99.99'), isTrue);
      expect(UpdateChecker.isNewer('1.9.9', '1.10.0'), isFalse);
    });
  });

  testWidgets('the notices at the start, and the switch in About', (tester) async {
    tester.view.physicalSize = const Size(390, 1400);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    var asked = 0;
    final services = await tester.runAsync(
      () => testServices(
        root: root,
        fetch: (_) async {
          asked++;
          return '{"tag_name": "v7.0.0"}';
        },
      ),
    );
    File(p.join(root.path, 'log', 'report.log')).writeAsStringSync('CRASH here');
    await tester.pumpWidget(AiocadApp(services: services!));
    await settle(tester);
    expect(find.byKey(const Key('updateNotice')), findsNothing);
    await tester.tap(find.text('Read the note'));
    await tabs(tester);
    expect(find.text('CRASH here'), findsOneWidget);
    await tester.pageBack();
    await tabs(tester);
    await tester.tap(find.descendant(of: find.byKey(const Key('crashNotice')), matching: find.text('Dismiss')));
    await tabs(tester);
    expect(find.byKey(const Key('crashNotice')), findsNothing);

    await tester.tap(find.byTooltip('About'));
    await tabs(tester);
    expect(find.byType(AboutScreen), findsOneWidget);
    expect(asked, 0);
    await tester.tap(find.byKey(const Key('updateCheck')));
    await tabs(tester);
    expect(asked, 1);
    await tester.tap(find.byKey(const Key('showLog')));
    await tabs(tester);
    expect(find.byKey(const Key('logText')), findsOneWidget);
    await tester.pageBack();
    await tabs(tester);
    await tester.pageBack();
    await tabs(tester);
    expect(find.byKey(const Key('updateNotice')), findsOneWidget);
    expect(find.text('Version 7.0.0 is available'), findsOneWidget);
  });
}
