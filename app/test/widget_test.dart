// SPDX-License-Identifier: GPL-3.0-or-later
// Shell tests on the host. Most need the engine:
//   AIOCAD_CORE_LIB=$PWD/../build/core/libaiocad_core.so flutter test
// There is no native viewport under `flutter test`; the viewport shows its "not available" state.
import 'dart:io';
import 'dart:typed_data';

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/tools.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aio_cad/src/model/units.dart';
import 'package:aio_cad/src/part/step_fields.dart';
import 'package:aio_cad/src/plan/preview_3d.dart';
import 'package:aio_cad/src/ui/pdf_ui.dart';
import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/src/services/file_dialogs.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart' show LogicalKeyboardKey, MethodChannel, TextInputAction;
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'pumps.dart';
import 'support.dart';

/// The list of the properties panel (its text fields scroll too).
Finder get panelScroller =>
    find.descendant(of: find.byKey(const Key('propertiesPanel')), matching: find.byType(Scrollable)).first;

void main() {
  // Engine tests are skipped when the engine isn't loaded (AIOCAD_CORE_LIB not set).
  final engineSkip = AiocadCore.instance == null;
  late Directory root;

  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_shell'));
  tearDown(() => root.deleteSync(recursive: true));

  Future<AiocadAppState> start(
    WidgetTester tester, {
    FakeFileDialogs? dialogs,
    bool useCore = true,
    bool resetPreferences = true,
    Size size = const Size(1280, 800),
  }) async {
    tester.view.physicalSize = size;
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final services = await tester.runAsync(
      () => testServices(root: root, dialogs: dialogs, useCore: useCore, resetPreferences: resetPreferences),
    );
    await tester.pumpWidget(AiocadApp(services: services!));
    final state = tester.state<AiocadAppState>(find.byType(AiocadApp));
    state.workspace.presentJob = <T>(job, label) => job.result; // no progress dialogs here
    // File I/O started from initState doesn't finish inside the test's fake-async zone.
    await tester.runAsync(state.workspace.refreshLists);
    await settle(tester);
    return state;
  }

  testWidgets('without the engine the start screen says so and New is disabled', (tester) async {
    await start(tester, useCore: false);
    expect(find.textContaining('could not be loaded'), findsOneWidget);
    final button = tester.widget<ButtonStyleButton>(find.byKey(const Key('newDocument')));
    expect(button.onPressed, isNull);
  });

  testWidgets('new document, add a box, edit, undo, redo; all three modes', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    expect(find.text('Untitled 1'), findsWidgets);
    expect(find.text('Draft'), findsOneWidget);
    expect(find.text('Plan'), findsOneWidget); // since M3

    await tester.tap(find.byKey(const Key('addBox')));
    await settle(tester);
    final s = app.workspace.active!;
    final box = s.bodies.single;
    expect(s.selected, box);
    final width = find.byKey(Key('prop-length-${boxPart(s.document, box, 'width')}'));
    expect(width, findsOneWidget);
    expect(find.text('Untitled 1 •'), findsWidgets);

    await tester.enterText(
      find.descendant(of: width, matching: find.byType(EditableText)),
      '55.5',
    );
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(boxSize(s.document, box, 'width'), 55.5);

    await tester.tap(find.byKey(const Key('undo')));
    await settle(tester);
    expect(boxSize(s.document, box, 'width'), 120);
    expect(fieldWithText('120'), findsOneWidget);
    await tester.tap(find.byKey(const Key('redo')));
    await settle(tester);
    expect(boxSize(s.document, box, 'width'), 55.5);

    // The engine rejects a zero width; the field shows why and nothing changes.
    await tester.enterText(
      find.descendant(of: width, matching: find.byType(EditableText)),
      '0',
    );
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(boxSize(s.document, box, 'width'), 55.5);
    expect(
      tester.widget<TextField>(find.descendant(of: width, matching: find.byType(TextField))).decoration!.errorText,
      isNotNull,
    );
  }, skip: engineSkip);

  testWidgets('phone layout: bottom bar, properties sheet, one document at a time', (tester) async {
    final app = await start(tester, size: const Size(390, 844), dialogs: FakeFileDialogs(savesInAppStorage: true));
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    expect(find.text('Draft'), findsOneWidget); // compact mode switcher
    await tester.tap(find.byKey(const Key('addBox')));
    await settle(tester);
    final s = app.workspace.active!;
    final box = s.bodies.single;
    await tester.tap(find.byKey(const Key('propertiesSheet')));
    await tester.pumpAndSettle(
      const Duration(milliseconds: 100),
      EnginePhase.sendSemanticsUpdate,
      const Duration(seconds: 2),
    );
    final height = find.byKey(Key('prop-length-${boxPart(s.document, box, 'height')}'));
    await tester.scrollUntilVisible(height, 100, scrollable: panelScroller);
    expect(height, findsOneWidget);
    await tester.enterText(
      find.descendant(of: height, matching: find.byType(EditableText)),
      '7',
    );
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(boxSize(s.document, box, 'height'), 7);

    // Saving on a phone goes into the app's own storage, under a name the user gives.
    await tester.tapAt(const Offset(195, 60)); // dismiss the sheet
    await tester.pumpAndSettle(
      const Duration(milliseconds: 100),
      EnginePhase.sendSemanticsUpdate,
      const Duration(seconds: 2),
    );
    await tester.tap(find.byKey(const Key('save')));
    await settle(tester);
    await tester.enterText(
      find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
      'bracket',
    );
    await tester.tap(find.byKey(const Key('askTextOk')));
    await settleUntil(tester, () => !s.isDirty, 'the save');
    expect(File(p.join(root.path, 'documents', 'bracket.aiocad')).existsSync(), isTrue);
  }, skip: engineSkip);

  testWidgets('keys typed into a field stay in the field; Delete removes the box only outside it', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('addBox')));
    await settle(tester);
    final s = app.workspace.active!;
    final box = s.bodies.single;
    final name = find.descendant(of: find.byKey(Key('prop-name-$box')), matching: find.byType(EditableText));
    await tester.tap(name);
    await settle(tester);
    for (final key in [LogicalKeyboardKey.backspace, LogicalKeyboardKey.delete]) {
      await tester.sendKeyEvent(key);
      await settle(tester);
      expect(s.bodies, [box], reason: '${key.keyLabel} in a text field must not delete the box');
    }
    await tester.sendKeyDownEvent(LogicalKeyboardKey.controlLeft);
    await tester.sendKeyEvent(LogicalKeyboardKey.keyZ);
    await tester.sendKeyUpEvent(LogicalKeyboardKey.controlLeft);
    await settle(tester);
    expect(s.document.undoLabel, 'Add box', reason: 'Ctrl+Z in a text field is the field\'s own undo');
    expect(s.selected, box);

    FocusManager.instance.primaryFocus?.unfocus();
    await settle(tester);
    await tester.sendKeyEvent(LogicalKeyboardKey.delete);
    await settle(tester);
    expect(s.bodies, isEmpty);
    await tester.sendKeyDownEvent(LogicalKeyboardKey.controlLeft);
    await tester.sendKeyEvent(LogicalKeyboardKey.keyZ);
    await tester.sendKeyUpEvent(LogicalKeyboardKey.controlLeft);
    await settle(tester);
    expect(s.bodies, [box]);
  }, skip: engineSkip);

  testWidgets('a step that fails says why in the properties; the file opens in Part mode', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('addBox')));
    await settle(tester);
    final s = app.workspace.active!;
    final body = s.bodies.single;
    expect(stepsOf(s.document, body), s.document.steps);
    final fillet = s.edit('Fillet', () {
      final id = s.document.createEntity('fillet');
      s.document.setRef(id, 'body', EntityRef(body));
      s.document.setShapes(id, 'edges', [ShapeRef(kind: 'edge', of: body, name: 'gone')]);
      return id;
    });
    final error = find.byKey(Key('step-error-$fillet'), skipOffstage: false);
    await settleUntil(tester, () => s.document.partState.step(fillet)?.status == StepStatus.failed, 'the rebuild');
    await settle(tester);
    await tester.scrollUntilVisible(error, 100, scrollable: panelScroller);
    expect(tester.widget<Text>(error).data, s.document.partState.step(fillet)!.message);

    // Gone with its body, and back with it.
    s.remove('Delete', body);
    await settle(tester);
    expect(s.hasPart, isFalse);
    s.undo();
    await settle(tester);
    expect(s.document.steps.length, 3);
  }, skip: engineSkip);

  testWidgets('units change how lengths are shown; layers can be added and hidden', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('addBox')));
    await settle(tester);
    final s = app.workspace.active!;
    s.setUnits('Change units', 'cm');
    await settle(tester);
    expect(fieldWithText('12'), findsOneWidget); // width 120 mm

    await tester.tap(find.text('Layers'));
    for (var i = 0; i < 10; i++) {
      await tester.pump(const Duration(milliseconds: 100)); // tab switch animation
    }
    await settle(tester);
    await tester.tap(find.byKey(const Key('addLayer')));
    await settle(tester);
    expect(s.layers.length, 2);
    final layer = s.layers.last;
    await tester.tap(find.byKey(Key('layer-visible-$layer')));
    await settle(tester);
    expect(s.document.getBool(layer, 'visible'), isFalse);
    expect(s.document.undoLabel, 'Hide layer');
  }, skip: engineSkip);

  testWidgets('save, close and reopen from recent files', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('addBox')));
    await settle(tester);
    final s = app.workspace.active!;
    s.setLength('Change width', boxPart(s.document, s.bodies.single, 'width'), 'length', 42);

    dialogs.nextSavePath = p.join(root.path, 'part.aiocad');
    await tester.tap(find.byKey(const Key('save')));
    await settleUntil(tester, () => !s.isDirty, 'the save');
    expect(s.title, 'part');
    expect(File(dialogs.nextSavePath!).existsSync(), isTrue);

    await tester.tap(find.byKey(const Key('menu')));
    await settle(tester);
    await tester.pump(const Duration(milliseconds: 400)); // the menu's entrance animation
    await tester.tap(find.byKey(const Key('menu-close')));
    await settle(tester);
    expect(app.workspace.sessions, isEmpty);
    // The list is written after the file is.
    await settleUntil(tester, () => find.text('Recent files').evaluate().isNotEmpty, 'the recent file');
    // The recent file shows the thumbnail saved in it.
    await settleUntil(tester, () => find.byType(Image).evaluate().isNotEmpty, 'the thumbnail');

    await tester.tap(find.text('part'));
    await settleUntil(tester, () => app.workspace.active != null, 'the document to open');
    final reopened = app.workspace.active!;
    expect(boxSize(reopened.document, reopened.bodies.single, 'width'), 42);
    expect(reopened.isDirty, isFalse);
  }, skip: engineSkip);

  testWidgets('open a DXF: notice and details; export as DXF', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    final fixture = File('../tests/fixtures/dxf/full_r2013.dxf');
    dialogs.nextPick = PickedDocument(name: 'plan.dxf', bytes: fixture.readAsBytesSync());
    await tester.tap(find.byKey(const Key('openDocument')));
    await settleUntil(tester, () => app.workspace.active != null, 'the import');
    final s = app.workspace.active!;
    expect(s.title, 'plan');
    expect(s.path, isNull); // saving asks for a new .aiocad file; the DXF is never overwritten
    expect(s.isDirty, isFalse);
    expect(s.document.list('circle'), hasLength(2));
    expect(find.byKey(const Key('dxf-banner')), findsOneWidget);
    expect(find.textContaining("aren't shown"), findsOneWidget);

    await tester.tap(find.text('Details'));
    await settle(tester);
    expect(find.text('Kept but not shown'), findsOneWidget);
    expect(find.text('HATCH: 2'), findsOneWidget);
    expect(find.text('IMAGE: 1'), findsOneWidget); // kept with its image definition (M3)
    expect(find.text('Not imported'), findsNothing); // nothing in this file is lost
    expect(find.textContaining('supporting records'), findsOneWidget);
    await tester.tap(find.text('OK'));
    await settle(tester);
    await tester.tap(find.byTooltip('Dismiss'));
    await settle(tester);
    expect(find.byKey(const Key('dxf-banner')), findsNothing);

    await tester.tap(find.byKey(const Key('menu')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export-dxf')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('dxf-version-AC1009')));
    await settleUntil(tester, () => find.text('DXF export').evaluate().isNotEmpty, 'the export report');
    expect(dialogs.exported.keys, contains('plan.dxf'));
    // R12 can't carry what was kept from the R2013 file: the report says so.
    expect(find.text('DXF export'), findsOneWidget);
    expect(find.text('Not written'), findsOneWidget);
    expect(find.textContaining("can't be written in R12"), findsOneWidget);
    await tester.tap(find.text('OK'));
    await settle(tester);

    final again = await tester.runAsync(
      () => AiocadDocument.importDxfBytes(app.workspace.core, dialogs.exported['plan.dxf']!).result,
    );
    expect(again!.report.version, 'AC1009');
    expect(again.document.list('circle'), hasLength(2));
    again.document.dispose();
  }, skip: engineSkip);

  testWidgets('open a DWG; export as DWG (experimental)', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    final fixture = File('../tests/fixtures/dwg/full_r2000.dwg');
    dialogs.nextPick = PickedDocument(name: 'site.DWG', bytes: fixture.readAsBytesSync());
    await tester.tap(find.byKey(const Key('openDocument')));
    await settleUntil(tester, () => app.workspace.active != null, 'the import');
    final s = app.workspace.active!;
    expect(s.title, 'site');
    expect(s.path, isNull); // the DWG is never overwritten
    expect(s.importFormat, 'DWG');
    expect(s.document.list('circle'), hasLength(2));
    expect(s.document.list('dimension'), hasLength(7));

    await tester.tap(find.byKey(const Key('menu')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export-dwg')));
    await settle(tester);
    expect(find.text('DWG export is experimental. Check the file in the program it is for.'), findsOneWidget);
    await tester.tap(find.byKey(const Key('dwg-version-AC1018')));
    await settleUntil(tester, () => dialogs.exported.containsKey('site.dwg'), 'the export');
    await settle(tester);
    expect(find.text('Exported as DWG'), findsOneWidget);
    final bytes = dialogs.exported['site.dwg']!;
    expect(String.fromCharCodes(bytes.take(6)), 'AC1018');
    final again = await tester.runAsync(() => AiocadDocument.importDwgBytes(app.workspace.core, bytes).result);
    expect(again!.report.version, 'AC1018');
    expect(again.document.list('circle'), hasLength(2));
    again.document.dispose();
  }, skip: engineSkip);

  testWidgets('files opened from other apps: a copy opens unsaved and is deleted', (tester) async {
    const channel = MethodChannel('io.github.madhurmishra9.aiocad/opened_files');
    final messenger = tester.binding.defaultBinaryMessenger;
    // As Android's OpenedFiles.kt hands them over: each copy alone in a folder of its own.
    final copies = Directory(p.join(root.path, 'cache', 'opened'));
    final dxfCopy = File(p.join(copies.path, 'a', 'site plan.dxf'))..createSync(recursive: true);
    File('../tests/fixtures/dxf/full_r2013.dxf').copySync(dxfCopy.path);
    final waiting = <Object?>[
      {'path': dxfCopy.path, 'name': 'site plan.dxf', 'copy': true},
      {'name': 'broken.aiocad', 'error': 'permission denied'},
    ];
    messenger.setMockMethodCallHandler(channel, (call) async {
      final out = List.of(waiting);
      waiting.clear();
      return out;
    });
    addTearDown(() => messenger.setMockMethodCallHandler(channel, null));
    final app = await start(tester);
    await settleUntil(tester, () => app.workspace.active != null, 'the opened file');
    final s = app.workspace.active!;
    expect(s.title, 'site plan');
    expect(s.path, isNull); // a copy: saving keeps it in the app, never in the other app's file
    await settleUntil(
      tester,
      () => find.textContaining('broken.aiocad: permission denied').evaluate().isNotEmpty,
      'the error',
    );
    expect(dxfCopy.existsSync(), isFalse);
    expect(Directory(p.join(copies.path, 'a')).existsSync(), isFalse);
    expect(copies.existsSync(), isTrue); // only the copy's own folder is removed
  }, skip: engineSkip);

  testWidgets('an autosaved document is offered for recovery after a crash', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('addBox')));
    await settle(tester);
    final edited = app.workspace.active!;
    edited.setLength('Change depth', boxPart(edited.document, edited.bodies.single, 'depth'), 'length', 33);
    await tester.runAsync(app.workspace.autosaveAll);

    // "Crash": the app goes away without closing its documents.
    await tester.pumpWidget(const SizedBox());
    final again = await start(tester, resetPreferences: false);
    expect(find.text('Recover unsaved changes'), findsOneWidget);
    final entry = again.workspace.recoveries.single;
    await tester.tap(find.byKey(Key('recover-${entry.key}')));
    await settle(tester);
    final s = again.workspace.active!;
    expect(boxSize(s.document, s.bodies.single, 'depth'), 33);
    expect(s.isDirty, isTrue);
  }, skip: engineSkip);

  test('length units format and parse', () {
    expect(formatLength(120, 'mm'), '120');
    expect(formatLength(120, 'cm'), '12');
    expect(formatLength(25.4, 'in'), '1');
    expect(formatLength(381, 'ft-in'), '1\' 3"');
    expect(formatLength(12.7, 'ft-in'), '0.5"');
    expect(parseLength('12', 'cm'), 120);
    expect(parseLength('1\' 3"', 'ft-in'), closeTo(381, 1e-9));
    expect(parseLength('5\'', 'ft-in'), closeTo(1524, 1e-9));
    expect(parseLength('2', 'ft-in'), closeTo(50.8, 1e-9));
    expect(parseLength('1,5', 'm'), 1500);
    expect(parseLength('abc', 'mm'), isNull);
    expect(parseLength('', 'mm'), isNull);
  });
  testWidgets('Plan mode: tap an automatic dimension and type its length', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    const corners = [Point2(0, 0), Point2(4000, 0), Point2(4000, 3000), Point2(0, 3000)];
    final walls = s.edit('Walls', () {
      return [
        for (var i = 0; i < 4; i++)
          () {
            final id = doc.createEntity('wall');
            doc.setPoint(id, 'start', corners[i]);
            doc.setPoint(id, 'end', corners[(i + 1) % 4]);
            return id;
          }(),
      ];
    });
    s.mode = WorkMode.plan;
    await settle(tester);
    final view = tester.widget<AiocadViewport>(find.byType(AiocadViewport)).controller!;
    // No engine viewport here: the view is set by hand, and only its middle takes taps.
    final size = tester.getSize(find.byKey(const Key('viewport')));
    Future<void> tap(Point2 at) async {
      view.view2d.value = View2D(
        cx: at.x,
        cy: at.y,
        mmPerPixel: 20,
        width: size.width.round(),
        height: size.height.round(),
        active: true,
      );
      await settle(tester);
      await tester.tapAt(tester.getCenter(find.byKey(const Key('viewport'))));
      await settle(tester);
    }

    // The whole width, below: 4230 over the outer faces.
    final field = find.byKey(const Key('planDimension'));
    await tap(const Point2(2000, -115 - 1000 - 625 - 400));
    expect(field, findsOneWidget);
    expect(tester.widget<TextField>(field).controller!.text, '4230');
    // Too short: the reason is in the dialog, and nothing changes.
    await tester.enterText(field, '100');
    await tester.tap(find.byKey(const Key('planDimensionOk')));
    await settle(tester);
    expect(find.textContaining('no length left'), findsOneWidget);
    await tester.enterText(field, '5000 + 230');
    await tester.tap(find.byKey(const Key('planDimensionOk')));
    await settle(tester);
    expect(field, findsNothing);
    expect(doc.getPoint(walls[1], 'start').x, closeTo(5000, 1e-9));
    s.undo();
    await settle(tester);
    // The other end.
    await tap(const Point2(2000, -115 - 1000 - 625 - 400));
    await tester.tap(find.text('Left'));
    await settle(tester);
    await tester.enterText(field, '4730');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(doc.getPoint(walls[0], 'start').x, closeTo(-500, 1e-9));
    expect(doc.getPoint(walls[1], 'start').x, closeTo(4000, 1e-9));
    // Draft mode doesn't ask.
    s.mode = WorkMode.draft;
    await settle(tester);
    await tap(const Point2(2000, -115 - 1000 - 625 - 400));
    expect(field, findsNothing);
  }, skip: engineSkip);

  testWidgets('Plan mode: walls with presets, a door, a window, a column; Delete takes openings', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    await tester.tap(find.text('Plan'));
    await settle(tester);
    expect(s.mode, WorkMode.plan);
    expect(find.text('Pick Wall to start a plan, or type WA. Walls join where they meet.'), findsOneWidget);
    expect(find.byKey(const Key('tool-wall')), findsOneWidget);
    expect(find.byKey(const Key('tool-line')), findsNothing); // Draft's Draw tools stay in Draft
    final field = find.byKey(const Key('commandField'));
    Future<void> type(String text) async {
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }

    // Three exterior walls and Close: four walls bound to the document's wall_ext.
    await tester.tap(find.byKey(const Key('tool-wall')));
    await settle(tester);
    expect(find.text('Wall: First point of the wall:'), findsOneWidget);
    expect(find.textContaining('(wall_ext), on the centre line'), findsOneWidget);
    for (final p in ['0,0', '4000,0', '4000,3000', '0,3000']) {
      await type(p);
    }
    // The options scroll sideways: Close is past the presets.
    await tester.ensureVisible(find.byKey(const Key('option-Close')));
    await tester.tap(find.byKey(const Key('option-Close')));
    await settle(tester);
    expect(doc.list('wall'), hasLength(4));
    final ext = variableNamed(doc, 'wall_ext');
    expect(ext, isNot(0));
    for (final w in doc.list('wall')) {
      expect(doc.getExpression(w, 'thickness'), 'wall_ext');
      expect(doc.getNumber(w, 'thickness'), 230);
    }
    final bottom = doc.list('wall').first;

    // An interior wall with the other preset, body to the left of the drawn line.
    await type('wa');
    await type('i');
    await type('j');
    expect(find.textContaining('(wall_int), body to the left'), findsOneWidget);
    await type('2000,0');
    await type('2000,3000');
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    final inner = doc.list('wall').last;
    expect(doc.getNumber(inner, 'thickness'), 115);
    expect(doc.getString(inner, 'justification'), 'left');

    // A door on the bottom wall and a sliding window on the right one.
    await type('door');
    await type('1000,40');
    expect(doc.list('opening'), hasLength(1));
    final door = doc.list('opening').single;
    expect(doc.getRef(door, 'wall').id, bottom);
    expect(doc.getString(door, 'kind'), 'door');
    expect(doc.getString(door, 'side'), 'left'); // the click was inside, left of the wall's line
    await type('1000,-2000');
    expect(find.text('Click on a wall long enough for the opening'), findsOneWidget);
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    await type('window');
    await type('t');
    expect(find.textContaining('Sliding window, '), findsOneWidget);
    await type('4000,1500');
    final window = doc.list('opening').last;
    expect(doc.getString(window, 'kind'), 'sliding_window');
    expect(doc.getNumber(window, 'sill'), 900);
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);

    // A round column of a typed size.
    await type('col');
    await type('s');
    await type('400');
    await type('1000,1500');
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    final column = doc.list('column').single;
    expect(doc.getString(column, 'shape'), 'round');
    expect(doc.getNumber(column, 'width'), 400);

    // Two spaces, unnamed; the Room tool names the left one where it's clicked.
    await tester.tap(find.byKey(const Key('roomsTab')));
    await settle(tester);
    expect(find.text('Unnamed space'), findsNWidgets(2));
    await type('rm');
    await type('9000,9000');
    expect(find.text("That isn't inside a space closed by walls"), findsOneWidget);
    await type('500,2500');
    expect(find.byKey(const Key('askText')), findsOneWidget);
    expect(fieldWithText('Room 1'), findsOneWidget);
    await tester.enterText(find.byKey(const Key('askText')), 'Bedroom');
    await tester.tap(find.byKey(const Key('askTextOk')));
    await settle(tester);
    final room = doc.list('room').single;
    expect(doc.entityName(room), 'Bedroom');
    expect(doc.getPoint(room, 'label'), const Point2(500, 2500));
    expect(find.text('Bedroom'), findsOneWidget);
    expect(find.text('Unnamed space'), findsOneWidget);
    // 4000 x 3000 outside on centre lines, 230 mm outer walls, the 115 mm wall left-justified
    // at x = 2000: the bedroom is 1885 x 2770 inside.
    expect(find.textContaining('Carpet 5.22 m²'), findsOneWidget);
    // Clicking it again renames it.
    await type('500,500');
    expect(fieldWithText('Bedroom'), findsOneWidget);
    await tester.enterText(find.byKey(const Key('askText')), 'Master bedroom');
    await tester.tap(find.byKey(const Key('askTextOk')));
    await settle(tester);
    expect(doc.list('room'), hasLength(1));
    expect(doc.entityName(room), 'Master bedroom');
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    // The other space is named from the schedule.
    await tester.tap(find.byKey(const Key('name-space-1')));
    await settle(tester);
    await tester.enterText(find.byKey(const Key('askText')), 'Kitchen');
    await tester.tap(find.byKey(const Key('askTextOk')));
    await settle(tester);
    expect(doc.list('room'), hasLength(2));
    expect(find.text('Unnamed space'), findsNothing);
    expect(s.selected, doc.list('room').last);
    expect(find.textContaining('floor built-up 13.66 m²'), findsOneWidget); // 4230 x 3230 outside
    await tester.tap(find.byKey(const Key('propertiesTab')));
    await settle(tester);

    // A double bed from the Library sheet, against the top wall's inside face.
    await tester.tap(find.byKey(const Key('tool-library')));
    await settle(tester);
    expect(find.byKey(const Key('library-sofa_3')), findsOneWidget);
    expect(find.byKey(const Key('library-socket')), findsNothing); // symbols have their own sheet
    await tester.enterText(find.byKey(const Key('librarySearch')), 'queen');
    await settle(tester);
    expect(find.byKey(const Key('library-sofa_3')), findsNothing);
    await tester.tap(find.byKey(const Key('library-bed_double')));
    await settle(tester);
    expect(find.text('Double bed: Move against a wall and click to place, or:'), findsOneWidget);
    await type('1000,2500');
    final bed = doc.list('insert').single;
    expect(doc.getPoint(bed, 'position'), const Point2(1000, 2885));
    expect(doc.getNumber(bed, 'rotation'), closeTo(180, 1e-9));
    expect(doc.entityName(doc.getRef(bed, 'layer').id), 'A-FURN');
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);

    // The site: a plot around the house, a front setback typed in Properties, facing west.
    await type('plot');
    await type('-2000,-3000');
    await type('@8000,9000');
    final plot = doc.list('plot').single;
    s.selection = [plot];
    await settle(tester);
    final front = find.byKey(Key('prop-setback-0-$plot'));
    await tester.enterText(find.descendant(of: front, matching: find.byType(EditableText)), '1500');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(doc.getNumbers(plot, 'setbacks'), [1500, 0, 0, 0]);
    expect(find.text('South'), findsOneWidget); // the front faces down while north is up
    await tester.tap(find.byKey(Key('prop-facing-$plot')));
    await settle(tester);
    await tester.tap(find.text('West').last);
    await settle(tester);
    expect(doc.getNumber(AC_ENTITY_DOCUMENT, 'north_angle'), closeTo(180, 1e-9));
    await type('north');
    await type('7000,-2000');
    await type('180');
    expect(doc.list('north_arrow'), hasLength(1));

    // The door's properties.
    s.selection = [door];
    await settle(tester);
    expect(find.byKey(Key('prop-offset-$door')), findsOneWidget);
    expect(find.byKey(Key('prop-kind-$door')), findsOneWidget);

    // Deleting the bottom wall takes its door; one undo brings both back.
    s.selection = [bottom];
    await settle(tester);
    await tester.sendKeyEvent(LogicalKeyboardKey.delete);
    await settle(tester);
    expect(doc.exists(bottom), isFalse);
    expect(doc.exists(door), isFalse);
    expect(doc.exists(window), isTrue);
    await tester.tap(find.byKey(const Key('undo')));
    await settle(tester);
    expect(doc.exists(bottom), isTrue);
    expect(doc.exists(door), isTrue);

    // Changing wall_ext changes every wall bound to it.
    s.edit('wall_ext', () => doc.setString(ext, 'expression', '300mm'));
    await settle(tester);
    expect(doc.getNumber(bottom, 'thickness'), 300);
  }, skip: engineSkip);

  testWidgets('Plan mode: floors are added, copied, named, moved and deleted', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    await tester.tap(find.text('Plan'));
    await settle(tester);
    Future<void> tap(String key) async {
      await tester.ensureVisible(find.byKey(Key(key)));
      await tester.tap(find.byKey(Key(key)));
      await settle(tester);
    }

    s.edit('house', () {
      const v = [Point2(0, 0), Point2(8000, 0), Point2(8000, 6000), Point2(0, 6000)];
      for (var i = 0; i < 4; i++) {
        final w = doc.createEntity('wall');
        doc.setPoint(w, 'start', v[i]);
        doc.setPoint(w, 'end', v[(i + 1) % 4]);
      }
      doc.createEntity('stair');
      doc.createEntity('roof');
    });
    await settle(tester);
    expect(find.text('Ground floor'), findsOneWidget);
    expect(find.byKey(const Key('floorUp')), findsNothing, reason: 'there is only one');

    await tap('floorSwitcher');
    await tap('floorCopy');
    await tester.enterText(find.byKey(const Key('floorCopyName')), 'Upstairs');
    await tap('floorCopyOk');
    expect([for (final f in doc.floors) f.name], ['Ground floor', 'Upstairs']);
    final up = doc.floors.last.id;
    expect(s.floor, up);
    expect(doc.listIn('wall', up), hasLength(4));
    expect(doc.listIn('roof', up), hasLength(1), reason: 'the roof moves up');
    expect(doc.listIn('roof', 0), isEmpty);

    await tap('floorAddAbove');
    await tap('askTextOk');
    expect(doc.floors, hasLength(3));
    final top = s.floor;
    expect(top, doc.floors.last.id);
    await tap('floorMoveDown');
    expect([for (final f in doc.floors) f.id], [0, top, up]);
    await tap('floorDelete');
    expect([for (final f in doc.floors) f.id], [0, up]);
    await tap('floorsClose');
    expect(find.byKey(const Key('floorsPanel')), findsNothing);
    s.undo();
    await settle(tester);
    expect(doc.floors, hasLength(3));
    s.redo();
    await settle(tester);

    s.floor = up;
    await settle(tester);
    expect(find.text('Upstairs'), findsOneWidget);
    await tap('floorDown');
    expect(s.floor, 0);
    expect(find.text('Ground floor'), findsOneWidget);
  });

  testWidgets('a picture: placed from Draft, its properties, missing and chosen again, in a DXF', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    final bytes = File('../tests/fixtures/pictures/corners.png').readAsBytesSync(); // 48 x 32
    late int id;
    s.edit('picture', () {
      id = doc.createEntity('image');
      doc
        ..setString(id, 'media', doc.addPicture(bytes).id)
        ..setNumber(id, 'width', 4800)
        ..setNumber(id, 'height', 3200);
    });
    await tester.tap(find.text('Draft'));
    await settle(tester);
    s.selection = [id];
    await settle(tester);
    expect(find.text('48 × 32 pixels'), findsOneWidget);
    Future<void> commit(String key, String text) async {
      final field = find.descendant(of: find.byKey(Key(key)), matching: find.byType(EditableText));
      await tester.ensureVisible(field);
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }

    await commit('prop-width-$id', '2400*2.5');
    expect(doc.getNumber(id, 'width'), 6000);
    expect(doc.getNumber(id, 'height'), closeTo(4000, 1e-9), reason: 'it keeps its proportions');
    await commit('prop-opacity-$id', '80 %');
    expect(doc.getNumber(id, 'opacity'), closeTo(0.8, 1e-12));
    await commit('prop-opacity-$id', '101');
    expect(doc.getNumber(id, 'opacity'), closeTo(0.8, 1e-12));

    // In a DXF, beside the drawing.
    await tester.tap(find.byKey(const Key('menu')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export-dxf')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('dxf-version-AC1027')));
    await settleUntil(tester, () => dialogs.exported.length > 1, 'the export');
    final written = dialogs.exported.entries.singleWhere((e) => e.key.startsWith('picture-'));
    expect(written.key, endsWith('.png'));
    expect(written.value, bytes);
    await settleUntil(tester, () => find.textContaining('keep them together').evaluate().isNotEmpty, 'the report');
    await tester.tap(find.text('OK'));
    await settle(tester);

    // One whose picture isn't in the file.
    s.edit('lost', () => doc.setString(id, 'media', 'a' * 64));
    await settle(tester);
    expect(find.byKey(Key('pictureMissing-$id')), findsOneWidget);
    expect(find.byKey(Key('pictureScale-$id')), findsNothing);
    dialogs.nextPicture = PickedDocument(
      name: 'corners.webp',
      bytes: File('../tests/fixtures/pictures/corners.webp').readAsBytesSync(),
    );
    await tester.ensureVisible(find.byKey(Key('pictureReplace-$id')));
    await tester.tap(find.byKey(Key('pictureReplace-$id')));
    await settleUntil(tester, () => doc.getString(id, 'media') != 'a' * 64, 'the picture');
    expect(doc.pictureSize(doc.getString(id, 'media')), (width: 48, height: 32));
  }, skip: engineSkip);

  testWidgets('a linked drawing: read from its file, updated, found beside this one, and in the properties', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    final ws = app.workspace;
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = ws.active!;
    final doc = s.document;
    final l = lookupAppLocalizations(const Locale('en'));
    final dir = Directory.systemTemp.createTempSync('aiocad_link');
    addTearDown(() => dir.deleteSync(recursive: true));
    final file = File('${dir.path}/other.aiocad');
    Future<void> write(double length) => tester.runAsync(() async {
      final other = AiocadDocument.create(ws.core);
      other.edit('l', () => other.setPoint(other.createEntity('line'), 'end', Point2(length, 0)));
      await other.save(file.path).result;
      other.dispose();
    });

    await write(1000);
    dialogs.nextPick = PickedDocument(name: 'other.aiocad', path: file.path);
    final read = (await tester.runAsync(() => ws.readLink(s, null, l)))!;
    expect((read.name, read.path, read.partial), ('other', file.path, false));
    expect(read.stamp, hasLength(64));
    late int id, block;
    s.edit('link', () {
      block = doc.link(0, read.name, read.path, read.stamp, read.document);
      id = doc.createEntity('insert');
      doc.setRef(id, 'block', EntityRef(block));
    });
    read.document.dispose();

    await tester.tap(find.text('Draft'));
    await settle(tester);
    s.selection = [id];
    await settle(tester);
    expect(find.textContaining('Linked: '), findsOneWidget);
    await write(3000);
    await tester.tap(find.byKey(Key('linkUpdate-$id')));
    await settleUntil(tester, () => doc.getPoint(doc.listIn('line', block).single, 'end').x == 3000, 'the update');
    await tester.tap(find.byKey(Key('linkUpdate-$id')));
    await settleUntil(tester, () => find.textContaining('up to date').evaluate().isNotEmpty, 'the answer');

    // A DXF, with what can't be shown; the file gone; and found beside this drawing.
    final dxf = File('${dir.path}/full.dxf')..writeAsBytesSync(File('../tests/fixtures/dxf/full_r2013.dxf').readAsBytesSync());
    final other = (await tester.runAsync(() => ws.readLink(s, dxf.path, l)))!;
    expect(other.partial, isTrue);
    expect(other.document.list('circle'), isNotEmpty);
    other.document.dispose();
    Future<String?> failure(String path) => tester.runAsync<String?>(() async {
      try {
        await ws.readLink(s, path, l);
        return null;
      } on StateError catch (e) {
        return e.message;
      }
    });
    expect(await failure('/nowhere/other.aiocad'), contains("Can't find"));
    await tester.runAsync(() => ws.save(s, '', path: '${dir.path}/this.aiocad'));
    final found = (await tester.runAsync(() => ws.readLink(s, '/nowhere/other.aiocad', l)))!;
    expect(found.path, file.path);
    found.document.dispose();
    expect(await failure('${dir.path}/this.aiocad'), contains('itself'));

    await tester.ensureVisible(find.byKey(Key('linkOwn-$id')));
    await tester.tap(find.byKey(Key('linkOwn-$id')));
    await settle(tester);
    expect(doc.getString(block, 'source'), '');
    expect(find.byKey(Key('linkOwn-$id')), findsNothing);
  }, skip: engineSkip);

  testWidgets('Plan mode: properties of stairs, beams, slabs and roofs', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    await tester.tap(find.text('Plan'));
    await settle(tester);
    late int stair, beam, slab, roof;
    s.edit('building', () {
      stair = doc.createEntity('stair');
      beam = doc.createEntity('beam');
      doc.setPoint(beam, 'end', const Point2(4000, 0));
      const v = [PointW(0, 0, 0), PointW(8000, 0, 0), PointW(8000, 6000, 0), PointW(0, 6000, 0)];
      slab = doc.createEntity('slab');
      doc.setPoints(slab, 'vertices', v);
      roof = doc.createEntity('roof');
      doc.setPoints(roof, 'vertices', v);
    });
    Future<void> commit(String key, String text) async {
      final field = find.descendant(of: find.byKey(Key(key)), matching: find.byType(EditableText));
      await tester.ensureVisible(field);
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }

    s.selection = [stair];
    await settle(tester);
    expect(find.textContaining('18 steps'), findsOneWidget);
    expect(find.textContaining('steep'), findsNothing);
    await commit('prop-steps-$stair', '10');
    expect(doc.getInt(stair, 'steps'), 10);
    expect(find.textContaining('steep'), findsOneWidget);
    await commit('prop-steps-$stair', '3.5');
    expect(doc.getInt(stair, 'steps'), 10, reason: 'only whole numbers');

    s.selection = [beam];
    await settle(tester);
    await commit('prop-depth-$beam', '500');
    expect(doc.getNumber(beam, 'depth'), 500);

    s.selection = [slab];
    await settle(tester);
    expect(find.byKey(Key('prop-thickness-$slab')), findsOneWidget);
    await tester.tap(find.byKey(Key('prop-opening-$slab')));
    await settle(tester);
    expect(doc.getBool(slab, 'opening'), isTrue);
    expect(find.byKey(Key('prop-thickness-$slab')), findsNothing);

    s.selection = [roof];
    await settle(tester);
    expect(find.textContaining('Highest point'), findsOneWidget);
    await commit('prop-pitch-$roof', '20');
    expect(doc.getNumber(roof, 'pitch'), 20);
    await tester.ensureVisible(find.byKey(Key('roofWalls-$roof')));
    await tester.tap(find.byKey(Key('roofWalls-$roof')));
    await settle(tester);
    expect(doc.getPoints(roof, 'vertices'), isEmpty);
    expect(find.byKey(Key('roofProblem-$roof')), findsOneWidget, reason: 'there are no walls');
  });

  testWidgets('Draft mode: tools from the rail and the command line, keys, mode memory', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    await tester.tap(find.text('Draft'));
    await settle(tester);
    expect(s.mode, WorkMode.draft);
    // The command line has the keyboard on wide screens.
    expect(FocusManager.instance.primaryFocus?.debugLabel, 'command');
    expect(find.byKey(const Key('commandBar')), findsOneWidget);
    expect(find.byKey(const Key('addBox')), findsNothing);
    expect(find.text('Pick a Draw tool, or type L for a line.'), findsOneWidget);

    // A line from the rail, points typed into the command line.
    await tester.tap(find.byKey(const Key('tool-line')));
    await settle(tester);
    expect(find.text('Line: Specify first point:'), findsOneWidget);
    final field = find.byKey(const Key('commandField'));
    for (final p in ['0,0', '@100,0', '@0,50']) {
      await tester.enterText(field, p);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }
    expect(s.document.list('line'), hasLength(2));
    expect(find.byKey(const Key('option-Close')), findsOneWidget);
    await tester.tap(find.byKey(const Key('option-Close')));
    await settle(tester);
    expect(s.document.list('line'), hasLength(3));
    expect(find.text('Pick a Draw tool, or type L for a line.'), findsNothing);
    expect(find.text('Type a command, or pick a tool'), findsOneWidget);

    // A bad expression keeps the text and shows the error.
    await tester.enterText(field, 'c');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(find.text('Circle: Specify centre point:'), findsOneWidget);
    await tester.enterText(field, '@x,1');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(find.text('@x,1'), findsOneWidget);
    expect(find.text('Circle: Specify centre point:'), findsNothing);

    // Esc in the command field cancels the tool; F8 toggles ortho over the drawing.
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    expect(find.text('Type a command, or pick a tool'), findsOneWidget);
    FocusManager.instance.primaryFocus?.unfocus();
    await settle(tester);
    final ortho = find.byKey(const Key('toggle-ortho'));
    expect(tester.widget<IconButton>(ortho).isSelected, isFalse);
    await tester.sendKeyEvent(LogicalKeyboardKey.f8);
    await settle(tester);
    expect(tester.widget<IconButton>(ortho).isSelected, isTrue);

    // Typing over the drawing goes to the command line.
    await tester.sendKeyEvent(LogicalKeyboardKey.keyL);
    await settle(tester);
    expect(fieldWithText('l'), findsOneWidget);
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(find.text('Line: Specify first point:'), findsOneWidget);
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);

    // Undo still works (one transaction per segment) and Part mode comes back.
    await tester.tap(find.byKey(const Key('undo')));
    await settle(tester);
    expect(s.document.list('line'), hasLength(2));
    await tester.tap(find.text('Part'));
    await settle(tester);
    expect(find.byKey(const Key('addBox')), findsOneWidget);
    expect(find.byKey(const Key('commandBar')), findsNothing);
  }, skip: engineSkip);

  testWidgets('Constrain automatically lists what it found; Auto is a toggle', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    s.mode = WorkMode.draft;
    await settle(tester);
    final ids = s.edit('draw', () {
      int line(Point2 a, Point2 b) {
        final id = doc.createEntity('line');
        doc.setPoint(id, 'start', a);
        doc.setPoint(id, 'end', b);
        return id;
      }

      return [
        line(const Point2(0, 0), const Point2(100, 0.4)),
        line(const Point2(100.2, 0), const Point2(150, 60)),
      ];
    });
    s.selection = ids;
    await settle(tester);
    await tester.enterText(find.byKey(const Key('commandField')), 'gcauto');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(find.text('Add 2'), findsOneWidget);
    // Without one kind it searches again; the row stays to switch it back on.
    await tester.tap(find.byKey(const Key('rules:horizontal')));
    await settle(tester);
    expect(find.text('Add 1'), findsOneWidget);
    expect(find.byKey(const Key('rules:horizontal')), findsOneWidget);
    // A tighter tolerance finds nothing.
    await tester.enterText(find.byKey(const Key('rulesDistance')), '0.1');
    await settle(tester);
    expect(tester.widget<FilledButton>(find.byKey(const Key('rulesAdd'))).onPressed, isNull);
    await tester.enterText(find.byKey(const Key('rulesDistance')), '0.5');
    await settle(tester);
    await tester.tap(find.byKey(const Key('rulesAdd')));
    await settle(tester);
    expect([for (final id in doc.list('constraint')) doc.getString(id, 'kind')], ['coincident']);
    expect(find.byKey(const Key('rulesAdd')), findsNothing);

    // Auto: a rectangle typed in keeps its shape.
    await tester.tap(find.byKey(const Key('toggle-autoRules')));
    await settle(tester);
    for (final text in ['rec', '0,100', '80,150']) {
      await tester.enterText(find.byKey(const Key('commandField')), text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }
    expect(doc.list('constraint'), hasLength(5));
  }, skip: engineSkip);

  testWidgets('A hatch follows its boundary, says when that is open, and can be detached', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    s.mode = WorkMode.draft;
    const corners = [Point2(0, 0), Point2(80, 0), Point2(80, -60), Point2(0, -60)];
    final sides = s.edit('Draw', () {
      return [
        for (var i = 0; i < 4; i++)
          () {
            final id = doc.createEntity('line');
            doc.setPoint(id, 'start', corners[i]);
            doc.setPoint(id, 'end', corners[(i + 1) % 4]);
            return id;
          }(),
      ];
    });
    final hatch = s.edit('Hatch', () => doc.hatchAt(const Point2(40, -30), const HatchFill(), tolerance: 0.1));
    s.selection = [hatch];
    await settle(tester);
    expect(find.text('Follows 4 objects'), findsOneWidget);
    expect(find.byKey(Key('glyph-$hatch')), findsNothing);
    s.edit('Move', () {
      doc.setPoint(sides[1], 'start', const Point2(120, 0));
      doc.setPoint(sides[1], 'end', const Point2(120, -60));
    });
    await settle(tester);
    expect(doc.hatchState(hatch), HatchState.open);
    expect(find.text("The hatch's boundary is open, so it keeps its last shape"), findsOneWidget);
    expect(find.byKey(Key('glyph-$hatch')), findsOneWidget);
    s.undo();
    await settle(tester);
    expect(find.byKey(Key('glyph-$hatch')), findsNothing);
    await tester.tap(find.byKey(Key('hatchDetach-$hatch')));
    await settle(tester);
    expect(doc.hatchState(hatch), HatchState.free);
    expect(find.byKey(Key('hatchDetach-$hatch')), findsNothing);
  }, skip: engineSkip);

  testWidgets('Constraints: chips that fit the selection, glyphs, the state, delete', (tester) async {
    final semantics = tester.ensureSemantics();
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    late int a, b;
    s.edit('Draw', () {
      a = s.document.createEntity('line');
      s.document.setPoint(a, 'start', const Point2(0, -40));
      s.document.setPoint(a, 'end', const Point2(60, -44));
      b = s.document.createEntity('line');
      s.document.setPoint(b, 'start', const Point2(0, -100)); // in sight of the default view
      s.document.setPoint(b, 'end', const Point2(60, -80));
    });
    s.mode = WorkMode.draft;
    await settle(tester);
    expect(find.byKey(const Key('constrainBar')), findsNothing);
    expect(find.byKey(const Key('rulesChip')), findsNothing); // an ordinary drawing looks as before

    // The drawing mustn't move when the chips appear: the next click would miss.
    final drawing = tester.getRect(find.byKey(const Key('viewport')));
    s.selection = [a, b];
    await settle(tester);
    expect(find.byKey(const Key('constrain-parallel')), findsOneWidget);
    expect(tester.getRect(find.byKey(const Key('viewport'))), drawing);
    expect(find.byKey(const Key('constrain-tangent')), findsNothing); // two lines
    await tester.tap(find.byKey(const Key('constrain-parallel')));
    await settle(tester);
    final rule = s.document.list('constraint').single;
    expect(find.text('DOF 7'), findsOneWidget);
    expect(find.byKey(const Key('constrain-parallel')), findsNothing); // it's there now
    expect(find.byKey(Key('glyph-$rule')), findsNWidgets(2)); // on each line
    expect(find.bySemanticsLabel('Parallel: Line #$a, Line #$b'), findsWidgets);

    // Perpendicular contradicts it: refused, naming it, and its glyph turns red.
    await tester.ensureVisible(find.byKey(const Key('constrain-perpendicular')));
    await tester.tap(find.byKey(const Key('constrain-perpendicular')));
    await settle(tester);
    expect(s.document.list('constraint'), [rule]);
    expect(find.textContaining('parallel (on #$a and #$b)'), findsOneWidget);

    // While a tool runs, a click on the chip is one on the drawing under it.
    final selected = s.selection;
    final draft = tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;
    draft.start(DraftToolKind.line);
    await settle(tester);
    expect(find.byKey(const Key('rulesChip')), findsOneWidget);
    expect(find.byKey(const Key('rulesChip')).hitTestable(), findsNothing);
    draft.escape();
    s.selection = selected;
    await settle(tester);
    expect(find.byKey(const Key('rulesChip')).hitTestable(), findsOneWidget);

    // The chip selects what can move; hiding takes the glyphs away.
    s.selection = const [];
    await settle(tester);
    await tester.tap(find.byKey(const Key('rulesChip')));
    await settle(tester);
    expect(s.selection, [a, b]);
    await tester.tap(find.byKey(const Key('rulesShown')));
    await settle(tester);
    expect(find.byKey(Key('glyph-$rule')), findsNothing);
    await tester.tap(find.byKey(const Key('rulesShown')));
    await settle(tester);

    // A glyph selects its constraint; from there to its objects, or delete it.
    await tester.tap(find.byKey(Key('glyph-$rule')).first);
    await settle(tester);
    expect(s.selection, [rule]);
    expect(find.text('Constraint: Parallel'), findsOneWidget);
    await tester.tap(find.byKey(const Key('ruleObjects')));
    await settle(tester);
    expect(s.selection, [a, b]);
    s.selected = rule;
    await settle(tester);
    await tester.tap(find.byKey(const Key('ruleDelete')));
    await settle(tester);
    expect(s.document.list('constraint'), isEmpty);
    expect(find.byKey(const Key('rulesChip')), findsNothing);
    s.undo();
    await settle(tester);
    expect(find.byKey(const Key('rulesChip')), findsOneWidget);

    // The Objects panel lists every constraint, also with the glyphs hidden.
    s.selection = const [];
    await tester.tap(find.byKey(const Key('objectsTab')));
    await settle(tester);
    await settle(tester); // the tab slides in
    expect(find.byKey(Key('constraint-$rule')), findsNothing);
    await tester.tap(find.byKey(const Key('objects-constraint')));
    await settle(tester);
    final row = find.byKey(Key('constraint-$rule'));
    expect(find.descendant(of: row, matching: find.text('Parallel: Line #$a, Line #$b')), findsOneWidget);
    await tester.tap(row);
    await settle(tester);
    expect(s.selection, [rule]);
    expect(find.text('Constraint: Parallel'), findsOneWidget);

    // Fixing both lines leaves nothing free. Erasing one says what went with it.
    s.selection = [a, b];
    await settle(tester);
    await tester.ensureVisible(find.byKey(const Key('constrain-fixed')));
    await tester.tap(find.byKey(const Key('constrain-fixed')));
    await settle(tester);
    expect(find.text('Fully constrained'), findsOneWidget);
    s.selection = [a];
    await tester.enterText(find.byKey(const Key('commandField')), 'e');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.list('line'), [b]);
    expect(find.text('2 constraints removed'), findsOneWidget);
    semantics.dispose();
  }, skip: engineSkip);

  testWidgets('A driving dimension: from the selection, placed, then its size in the command line', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    late int line;
    s.edit('Draw', () {
      line = s.document.createEntity('line');
      s.document.setPoint(line, 'start', const Point2(0, -40));
      s.document.setPoint(line, 'end', const Point2(60, -40));
    });
    s.mode = WorkMode.draft;
    s.selection = [line];
    await settle(tester);
    final drawing = tester.getRect(find.byKey(const Key('viewport')));
    await tester.ensureVisible(find.byKey(const Key('constrain-length')));
    await tester.tap(find.byKey(const Key('constrain-length')));
    await settle(tester);
    final field = find.byKey(const Key('commandField'));
    TextEditingController text() => tester.widget<TextField>(field).controller!;
    Future<void> type(String t) async {
      await tester.enterText(field, t);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }

    await type('30,-60');
    final dim = s.document.list('dimension').single;
    expect(s.document.getBool(dim, 'driving'), isTrue);
    // Its measured size is there to be typed over.
    expect(text().text, '60');
    expect(text().selection, const TextSelection(baseOffset: 0, extentOffset: 2));
    expect(find.textContaining('Dimension size'), findsOneWidget);
    expect(tester.getRect(find.byKey(const Key('viewport'))), drawing);
    await type('75');
    expect(text().text, '');
    final a = s.document.getPoint(line, 'start'), b = s.document.getPoint(line, 'end');
    expect(b.x - a.x, closeTo(75, 1e-6));
    await settleUntil(tester, () => find.byKey(Key('glyph-$dim')).evaluate().isNotEmpty, 'its lock');

    // The lock selects it: the size again, and in the panel whether it drives.
    await tester.tap(find.byKey(Key('glyph-$dim')));
    await settle(tester);
    expect(s.selection, [dim]);
    await tester.tap(find.byKey(const Key('dimensionSize')));
    await settle(tester);
    expect(text().text, '75');
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    expect(text().text, '');
    await tester.tap(find.byKey(Key('prop-driving-$dim')));
    await settle(tester);
    expect(s.document.getBool(dim, 'driving'), isFalse);
    expect(find.text('Measured: 75'), findsOneWidget);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('Constraints on a phone: the chips sit in the prompt area', (tester) async {
    final app = await start(tester, size: const Size(360, 740));
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    late int line, circle;
    s.edit('Draw', () {
      line = s.document.createEntity('line');
      s.document.setPoint(line, 'end', const Point2(60, 0));
      circle = s.document.createEntity('circle');
      s.document.setPoint(circle, 'centre', const Point2(30, 25));
      s.document.setNumber(circle, 'radius', 20);
    });
    s.mode = WorkMode.draft;
    s.selection = [line, circle];
    await settle(tester);
    await tester.tap(find.byKey(const Key('constrain-tangent')));
    await settle(tester);
    expect(s.document.list('constraint'), hasLength(1));
    expect(find.text('DOF 6'), findsOneWidget);

    // Choosing it in the list of objects closes the sheet, to show it.
    s.selection = const [];
    await settle(tester);
    await tester.tap(find.byKey(const Key('objectsSheet')));
    await settle(tester);
    await settle(tester); // the sheet slides in
    await tester.tap(find.byKey(const Key('objects-constraint')));
    await settle(tester);
    await tester.tap(find.byKey(Key('constraint-${s.document.list('constraint').single}')));
    await settle(tester);
    expect(s.selection, s.document.list('constraint'));
    await settleUntil(tester, () => find.byKey(const Key('objectsPanel')).evaluate().isEmpty, 'the sheet to close');

    // The number field shows by itself for a dimension's size.
    s.selection = [circle];
    await settle(tester);
    expect(find.byKey(const Key('commandField')), findsNothing);
    await tester.ensureVisible(find.byKey(const Key('constrain-radius')));
    await tester.tap(find.byKey(const Key('constrain-radius')));
    await settle(tester);
    await tester.tapAt(tester.getCenter(find.byKey(const Key('viewport'))));
    await settle(tester);
    final field = find.byKey(const Key('commandField'));
    expect(field, findsOneWidget);
    await tester.enterText(field, '15');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.getNumber(circle, 'radius'), closeTo(15, 1e-9));
    expect(field, findsNothing);

    // Every tool can be reached in the sheet.
    await tester.tap(find.byKey(const Key('drawSheet')));
    await settle(tester);
    await tester.scrollUntilVisible(find.byKey(const Key('tool-driveDiameter')), 100,
        scrollable: find.byType(Scrollable).last);
    await tester.tap(find.byKey(const Key('tool-driveDiameter')));
    await settle(tester);
    expect(find.textContaining('Select arc or circle'), findsOneWidget);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('Draft panels: properties with expressions, variables, layer lock, Delete', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    await tester.tap(find.text('Draft'));
    await settle(tester);
    final field = find.byKey(const Key('commandField'));
    Future<void> type(String t) async {
      await tester.enterText(field, t);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }

    await type('c');
    await type('0,0');
    await type('10');
    final c = s.document.list('circle').single;
    expect(find.byKey(const Key('nothingSelected')), findsOneWidget);
    expect(find.byKey(const Key('variablesTab')), findsOneWidget);

    // A variable, then the radius bound to it.
    await tester.tap(find.byKey(const Key('variablesTab')));
    await tabs(tester);
    await tester.tap(find.byKey(const Key('addVariable')));
    await settle(tester);
    await tester.enterText(find.byKey(const Key('variableName')), 'r');
    await tester.enterText(find.byKey(const Key('variableExpression')), '15');
    await tester.tap(find.byKey(const Key('variableOk')));
    await settle(tester);
    final r = s.document.list('variable').single;
    expect(s.document.getNumber(r, 'value'), 15);

    await tester.tap(find.byKey(const Key('propertiesTab')));
    await tabs(tester);
    s.selection = [c];
    await settle(tester);
    expect(find.text('Circle'), findsWidgets);
    final radius = find.byKey(Key('prop-radius-$c'));
    await tester.enterText(find.descendant(of: radius, matching: find.byType(EditableText)), 'r*2');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.getNumber(c, 'radius'), 30);
    expect(s.document.getExpression(c, 'radius'), 'r*2');
    expect(find.text('= 30'), findsOneWidget);
    // A bad one is shown, not applied.
    await tester.enterText(find.descendant(of: radius, matching: find.byType(EditableText)), 'nope+1');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.getNumber(c, 'radius'), 30);
    // Changing the variable moves the circle's radius.
    s.edit('r', () => s.document.setString(r, 'expression', '5'));
    await settle(tester);
    expect(s.document.getNumber(c, 'radius'), 10);
    // A typed centre in the current units.
    final cx = find.byKey(Key('prop-centre-X-$c'));
    await tester.enterText(find.descendant(of: cx, matching: find.byType(EditableText)), '2*r');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.getPoint(c, 'centre').x, 10);

    expect(s.selection, [c]);

    // A locked layer drops its objects from the selection; Delete erases the rest.
    await type('l');
    await type('0,0');
    await type('@10,0');
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    final line = s.document.list('line').single;
    s.selection = [c, line];
    await settle(tester);
    expect(find.text('2 objects selected'), findsOneWidget);
    await tester.tap(find.byKey(const Key('layersTab')));
    await tabs(tester);
    final layer = s.layers.single;
    await tester.tap(find.byKey(Key('layer-lock-$layer')));
    await settle(tester);
    expect(s.document.getBool(layer, 'locked'), isTrue);
    expect(s.selection, isEmpty);
    await tester.tap(find.byKey(Key('layer-lock-$layer')));
    await settle(tester);
    s.selection = [line];
    await settle(tester);
    expect(fieldWithText(''), findsWidgets);
    await tester.tap(field);
    await tester.sendKeyEvent(LogicalKeyboardKey.delete);
    await settle(tester);
    expect(s.document.exists(line), isFalse);
    expect(s.document.exists(c), isTrue);

    // Modify by command with the selection made first.
    s.selection = [c];
    await type('m');
    await type('0,0');
    await type('@5,0');
    expect(s.document.getPoint(c, 'centre').x, 15);
    // Esc with no tool clears the selection.
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    await settle(tester);
    expect(s.selection, isEmpty);
  }, skip: engineSkip);

  testWidgets('Dimension style: sizes and the multiplier', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    await tester.tap(find.text('Draft'));
    await settle(tester);
    final rail = find.ancestor(of: find.byKey(const Key('tool-line')), matching: find.byType(Scrollable));
    await tester.scrollUntilVisible(find.byKey(const Key('tool-dimLinear')), 100, scrollable: rail.first);
    await tester.scrollUntilVisible(find.byKey(const Key('tool-measure')), 100, scrollable: rail.first);
    await tester.tap(find.byIcon(Icons.more_vert));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-dimstyle')));
    await tabs(tester);
    final scale = find.descendant(of: find.byKey(const Key('dimScaleAll')), matching: find.byType(EditableText));
    await tester.enterText(scale, '100');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.getNumber(AC_ENTITY_DOCUMENT, 'dim_text_height'), 250);
    expect(s.document.getNumber(AC_ENTITY_DOCUMENT, 'dim_ext_beyond'), 125);
    expect(tester.widget<EditableText>(scale).controller.text, ''); // applied once, not on blur
    final height = find.byKey(const Key('prop-dim_text_height-$AC_ENTITY_DOCUMENT'));
    await tester.enterText(find.descendant(of: height, matching: find.byType(EditableText)), '300');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.getNumber(AC_ENTITY_DOCUMENT, 'dim_text_height'), 300);
    s.undo();
    expect(s.document.getNumber(AC_ENTITY_DOCUMENT, 'dim_text_height'), 250);
  }, skip: engineSkip);

  testWidgets('Fonts: the app\'s own, and a file kept in the document', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    await tester.tap(find.text('Draft'));
    await settle(tester);
    int newText(String says) {
      final id = s.document.createEntity('text');
      s.document.setString(id, 'text', says);
      return id;
    }

    final [text, other] = s.edit('texts', () => [newText('Room 1'), newText('Room 2')]);
    s.selection = [text, other];
    await settle(tester);
    Future<void> choose(String name) async {
      final field = find.byKey(Key('prop-font-$text'));
      await tester.ensureVisible(field);
      await tester.tap(field);
      await settle(tester);
      await tester.tap(find.text(name).last);
      await settle(tester);
    }

    await choose('Noto Sans');
    expect(s.document.getString(other, 'font'), 'sans');
    expect(s.textFont, 'sans');

    s.selection = [text];
    await settle(tester);
    // Cancelled, then a file that is no font, then one that is.
    await choose('Add font file…');
    expect(s.document.getString(text, 'font'), 'sans');
    dialogs.nextFont = PickedDocument(name: 'x.ttf', bytes: Uint8List.fromList(List.filled(64, 65)));
    await choose('Add font file…');
    expect(find.textContaining('TrueType'), findsOneWidget);
    dialogs.nextFont = PickedDocument(
      name: 'bold.ttf',
      bytes: await tester.runAsync(() => File('../third_party/fonts/noto/NotoSans-Bold.ttf').readAsBytes()),
    );
    await choose('Add font file…');
    final font = s.document.getString(text, 'font');
    expect(font, hasLength(64));
    expect(s.fontNames, {font: 'Noto Sans Bold'});
    expect(s.document.getString(other, 'font'), 'sans');
    expect(find.byKey(Key('prop-font-$text')), findsOneWidget);
    expect(s.textFont, font);
    s.undo();
    await settle(tester);
    expect(s.document.getString(text, 'font'), 'sans');
    expect(s.textFont, 'standard');
  });

  testWidgets('Named dimension styles, for new dimensions and for those that are there', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    await tester.tap(find.text('Draft'));
    await settle(tester);
    await tester.tap(find.byIcon(Icons.more_vert));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-dimstyle')));
    await tabs(tester);
    await tester.tap(find.byKey(const Key('addDimStyle')));
    await settle(tester);
    final style = s.dimStyle;
    expect(s.document.entityName(style), 'Style 1');
    Future<void> type(Key key, String text) async {
      final field = find.descendant(of: find.byKey(key), matching: find.byType(EditableText));
      await tester.ensureVisible(field);
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }

    await type(Key('dimStyleName-$style'), 'Architect');
    await type(Key('prop-dim_text_height-$style'), '5');
    await type(Key('dim_suffix-$style'), ' ca.');
    final tip = find.byKey(Key('dim_tip-$style'));
    await tester.ensureVisible(tip);
    await tester.tap(tip);
    await settle(tester);
    await tester.tap(find.text('Slanted ticks').last);
    await settle(tester);
    expect(s.document.getString(style, 'dim_tip'), 'tick');
    expect(s.document.getNumber(style, 'dim_text_height'), 5);
    expect(s.document.getNumber(AC_ENTITY_DOCUMENT, 'dim_text_height'), 2.5);
    await tester.tap(find.text('Close'));
    await settle(tester);

    final dim = s.edit('dim', () {
      final id = s.document.createEntity('dimension');
      s.document.setPoints(id, 'points', const [PointW(0, 0), PointW(100, 0), PointW(0, 20)]);
      return id;
    });
    s.selection = [dim];
    await settle(tester);
    expect(s.document.dimensionText(dim).text, '100');
    await tester.tap(find.byKey(Key('prop-style-$dim-0')));
    await settle(tester);
    await tester.tap(find.text('Architect').last);
    await settle(tester);
    expect(s.document.getRef(dim, 'style').id, style);
    expect(s.document.dimensionText(dim).text, '100 ca.');

    // Without its style it looks as the document says.
    await tester.tap(find.byIcon(Icons.more_vert));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-dimstyle')));
    await tabs(tester);
    await tester.tap(find.byKey(const Key('deleteDimStyle')));
    await settle(tester);
    expect(s.dimStyle, 0);
    expect(s.document.dimensionText(dim).text, '100');
  }, skip: engineSkip);

  testWidgets('Clear out unused items: what is chosen goes, in one undo step', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!, doc = s.document;
    await tester.tap(find.text('Draft'));
    await settle(tester);
    Future<void> open() async {
      await tester.tap(find.byKey(const Key('menu')));
      await settle(tester);
      await tester.tap(find.byKey(const Key('menu-purge')));
      await settle(tester);
    }

    await open();
    expect(find.text('Everything in this document is used'), findsOneWidget);
    tester.state<ScaffoldMessengerState>(find.byType(ScaffoldMessenger)).clearSnackBars();
    late int idle, inBlock, block, style;
    s.edit('content', () {
      idle = doc.createEntity('layer', name: 'Idle');
      inBlock = doc.createEntity('layer', name: 'In the block');
      block = doc.createEntity('block', name: 'Old');
      style = doc.createEntity('dim_style', name: 'Small');
      final line = doc.createEntity('line');
      doc.setRef(line, 'owner', EntityRef(block));
      doc.setRef(line, 'layer', EntityRef(inBlock));
    });
    await settle(tester);
    await open();
    expect(find.text('Remove 4'), findsOneWidget);
    await tester.tap(find.byKey(Key('purge-$block')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('purge-remove')));
    await settle(tester);
    expect(find.textContaining('1 stays, as a block you kept uses it'), findsOneWidget);
    expect([doc.exists(idle), doc.exists(style), doc.exists(inBlock), doc.exists(block)], [false, false, true, true]);
    expect(doc.undoLabel, 'Clear out unused items');
    s.undo();
    expect(doc.exists(idle), isTrue);
  }, skip: engineSkip);

  testWidgets('A floor finish from the list', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.text('Plan'));
    await settle(tester);
    final s = app.workspace.active!;
    final room = s.edit('room', () => s.document.createEntity('room', name: 'Study'));
    s.selection = [room];
    await settle(tester);
    await tester.ensureVisible(find.byKey(Key('finishes-$room')));
    await tester.tap(find.byKey(Key('finishes-$room')));
    await settle(tester);
    await tester.tap(find.text('Marble'));
    await settle(tester);
    expect(s.document.getString(room, 'finish'), 'Marble');
    expect(find.widgetWithText(TextField, 'Marble'), findsOneWidget);
  }, skip: engineSkip);

  testWidgets('Group and ungroup', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    await tester.tap(find.text('Draft'));
    await settle(tester);
    final ids = s.edit('circles', () => [for (var i = 0; i < 3; ++i) s.document.createEntity('circle')]);
    s.selection = ids.sublist(0, 2);
    await settle(tester);
    expect(find.byKey(const Key('ungroup')), findsNothing);
    await tester.tap(find.byKey(const Key('group')));
    await settle(tester);
    final group = s.document.list('group').single;
    expect(s.document.getRefs(group, 'members'), ids.sublist(0, 2));
    expect(find.byKey(const Key('group')), findsNothing); // it is one already
    expect(s.withGroups([ids[0], ids[2]]), [ids[0], ids[2], ids[1]]);
    final name = find.descendant(of: find.byKey(Key('groupName-$group')), matching: find.byType(EditableText));
    await tester.enterText(name, 'Pair');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(s.document.entityName(group), 'Pair');
    await tester.tap(find.byKey(const Key('wholeGroups')));
    await settle(tester);
    expect(s.withGroups([ids[0]]), [ids[0]]);
    await tester.tap(find.byKey(const Key('ungroup')));
    await settle(tester);
    expect(s.document.list('group'), isEmpty);
    expect(s.document.list('circle'), ids);
    // By keys.
    s.selection = ids;
    await settle(tester);
    await tester.sendKeyDownEvent(LogicalKeyboardKey.controlLeft);
    await tester.sendKeyEvent(LogicalKeyboardKey.keyG);
    await tester.sendKeyUpEvent(LogicalKeyboardKey.controlLeft);
    await settle(tester);
    expect(s.document.getRefs(s.document.list('group').single, 'members'), ids);
  }, skip: engineSkip);

  testWidgets('Plan mode: Export as drawing opens the plan as lines, hatches and text', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.text('Plan'));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    s.edit('walls', () {
      const pts = [Point2(0, 0), Point2(4000, 0), Point2(4000, 3000), Point2(0, 3000)];
      for (var i = 0; i < 4; i++) {
        final w = doc.createEntity('wall');
        doc.setPoint(w, 'start', pts[i]);
        doc.setPoint(w, 'end', pts[(i + 1) % 4]);
      }
      final room = doc.createEntity('room', name: 'Study');
      doc.setPoint(room, 'label', const Point2(2000, 1500));
    });
    await settle(tester);
    expect(find.byKey(const Key('menu-export-drawing')), findsNothing);
    await tester.tap(find.byKey(const Key('menu')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export-drawing')));
    await settle(tester);
    final g = app.workspace.active!;
    expect(g, isNot(same(s)));
    expect(g.title, '${s.title} (drawing)');
    expect(g.mode, WorkMode.draft);
    expect(g.document.isDirty, isFalse);
    expect(g.document.list('wall'), isEmpty);
    final layers = {for (final id in g.document.list('layer')) g.document.entityName(id): id};
    expect(layers.keys, containsAll(['A-WALL', 'A-WALL-PATT', 'A-AREA-IDEN', 'A-ANNO-DIMS']));
    final texts = g.document.list('text');
    expect(texts, hasLength(1));
    expect(g.document.getString(texts.single, 'text'), startsWith('Study\n'));
    // The plan itself is untouched.
    expect(doc.list('wall'), hasLength(4));
  }, skip: engineSkip);

  testWidgets('Export as PDF: a preview of the page, the scale, and the file', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.text('Plan'));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    s.edit('walls', () {
      const pts = [Point2(0, 0), Point2(5000, 0), Point2(5000, 3500), Point2(0, 3500)];
      for (var i = 0; i < 4; i++) {
        final w = doc.createEntity('wall');
        doc.setPoint(w, 'start', pts[i]);
        doc.setPoint(w, 'end', pts[(i + 1) % 4]);
      }
      doc.setPoint(doc.createEntity('room', name: 'Office'), 'label', const Point2(2500, 1750));
    });
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('menu-export-pdf')));
    await settleUntil(tester, () => find.byKey(const Key('pdf-preview')).evaluate().isNotEmpty, 'the preview');
    final state = tester.state<PdfExportDialogState>(find.byType(PdfExportDialog));
    // A plan: 1:100, monochrome, with its schedule, on A3.
    expect(state.options.scale, 100);
    expect(state.options.monochrome, isTrue);
    expect(state.preview!.layout.table, isNotNull);
    expect(find.text('A3 · 1:100'), findsOneWidget);
    await tester.tap(find.byKey(const Key('pdf-scale')));
    await settle(tester);
    await tester.tap(find.text('1:50').last);
    await settleUntil(tester, () => state.preview!.layout.scale == 50 && !state.loading, 'the 1:50 preview');
    expect(find.text('A3 · 1:50'), findsOneWidget);
    await tester.tap(find.byKey(const Key('pdf-export')));
    await settleUntil(tester, () => dialogs.exported.isNotEmpty, 'the export');
    final bytes = dialogs.exported['${s.title}.pdf']!;
    expect(String.fromCharCodes(bytes.take(8)), '%PDF-1.4');
    expect(find.text('PDF exported at 1:50'), findsOneWidget);
  }, skip: engineSkip);

  testWidgets('Export a drawing over several pages, as SVG and as PNG', (tester) async {
    final dialogs = FakeFileDialogs();
    final app = await start(tester, dialogs: dialogs);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    s.edit('line', () => doc.setPoint(doc.createEntity('line'), 'end', const Point2(300, 20)));
    s.mode = WorkMode.draft;
    await settle(tester);
    Future<PdfExportDialogState> open(String format) async {
      await tester.tap(find.byKey(const Key('menu')));
      await settle(tester);
      await tester.tap(find.byKey(const Key('menu-export')));
      await settle(tester);
      await tester.tap(find.byKey(Key('menu-export-$format')));
      await settleUntil(tester, () => find.byKey(const Key('pdf-preview')).evaluate().isNotEmpty, 'the preview');
      return tester.state<PdfExportDialogState>(find.byType(PdfExportDialog));
    }

    Future<void> choose(PdfExportDialogState state, String field, String value) async {
      await tester.ensureVisible(find.byKey(Key(field)));
      await tester.tap(find.byKey(Key(field)));
      await settle(tester);
      await tester.tap(find.text(value).last);
      await settle(tester);
      await settleUntil(tester, () => !state.loading, value);
    }

    Future<List<int>> export(String name) async {
      await tester.tap(find.byKey(const Key('pdf-export')));
      await settleUntil(tester, () => dialogs.exported.containsKey(name), name);
      await settle(tester);
      return dialogs.exported[name]!;
    }

    // Fitted, it is one page. At 1:1 on A4 the line needs two.
    var state = await open('pdf');
    expect(tester.widget<SwitchListTile>(find.byKey(const Key('pdf-tiles'))).onChanged, isNull);
    await choose(state, 'pdf-paper', 'A4');
    await choose(state, 'pdf-scale', '1:1');
    await tester.ensureVisible(find.byKey(const Key('pdf-tiles')));
    await tester.tap(find.byKey(const Key('pdf-tiles')));
    await settleUntil(tester, () => find.text('Page 1 of 2').evaluate().isNotEmpty, 'two pages');
    await tester.tap(find.byKey(const Key('pdf-next')));
    await settleUntil(tester, () => find.text('Page 2 of 2').evaluate().isNotEmpty, 'the second');
    expect(String.fromCharCodes(await export('${s.title}.pdf')), contains('/Count 2'));
    expect(find.text('PDF of 2 pages exported at 1:1'), findsOneWidget);

    // SVG: cut to the drawing at first.
    state = await open('svg');
    expect(state.options.paper, paperOfDrawing);
    expect(state.options.scale, 1);
    expect(find.text('310 × 30 mm · 1:1'), findsOneWidget);
    expect(find.byKey(const Key('pdf-tiles')), findsNothing);
    expect(String.fromCharCodes(await export('${s.title}.svg')), contains('width="310mm" height="30mm"'));

    state = await open('png');
    await choose(state, 'pdf-dpi', '150');
    await choose(state, 'pdf-paper', 'A4');
    expect(state.options.scale, 0); // fits the page again
    final png = await export('${s.title}.png');
    expect(png.sublist(1, 4), 'PNG'.codeUnits);
    expect(png[18] * 256 + png[19], (297 / 25.4 * 150).round());
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('Export as PDF: pick a window in the drawing', (tester) async {
    final app = await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final doc = s.document;
    s.edit('line', () => doc.setPoint(doc.createEntity('line'), 'end', const Point2(300, 200)));
    s.mode = WorkMode.draft;
    await settle(tester);
    Future<PdfExportDialogState> dialog() async {
      await settleUntil(tester, () => find.byKey(const Key('pdf-preview')).evaluate().isNotEmpty, 'the preview');
      return tester.state<PdfExportDialogState>(find.byType(PdfExportDialog));
    }

    Future<void> open() async {
      await tester.tap(find.byKey(const Key('menu')));
      await settle(tester);
      await tester.tap(find.byKey(const Key('menu-export')));
      await settle(tester);
      await tester.tap(find.byKey(const Key('menu-export-pdf')));
      await dialog();
    }

    Future<void> pick() async {
      await tester.ensureVisible(find.byKey(const Key('pdf-pick-window')));
      await tester.tap(find.byKey(const Key('pdf-pick-window')));
      await settle(tester);
      expect(find.byType(PdfExportDialog), findsNothing);
      expect(find.text('Window to print: Specify first corner:'), findsOneWidget);
    }

    final field = find.byKey(const Key('commandField'));
    Future<void> type(String text) async {
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }

    await open();
    await tester.tap(find.byKey(const Key('pdf-monochrome')));
    await pick();
    await type('100,80');
    await type('20,10');
    var state = await dialog();
    expect(state.options.window!.toJson(), [20, 10, 100, 80]);
    expect(state.options.clip, isTrue);
    expect(state.options.monochrome, isTrue); // as it was set before
    expect(find.text('The picked window'), findsOneWidget);
    expect(doc.list('polyline'), isEmpty);
    // Esc while picking goes back, with the window from before.
    await pick();
    await tester.sendKeyEvent(LogicalKeyboardKey.escape);
    state = await dialog();
    expect(state.options.window!.toJson(), [20, 10, 100, 80]);
    // Going on to something else ends it.
    await pick();
    s.mode = WorkMode.plan;
    await settle(tester);
    await tester.tap(find.byKey(const Key('tool-wall')));
    await settle(tester);
    expect(find.byType(PdfExportDialog), findsNothing);
  }, skip: engineSkip);

  testWidgets('Plan mode: the 3D preview beside the drawing, or in its place on a phone', (tester) async {
    await start(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    expect(find.byKey(const Key('toggle3d')), findsNothing); // Plan mode only
    await tester.tap(find.text('Plan'));
    await settle(tester);
    await tester.tap(find.byKey(const Key('toggle3d')));
    await settle(tester);
    // Beside the drawing: both viewports and the command bar.
    expect(find.byKey(const Key('planPreview')), findsOneWidget);
    expect(find.byKey(const Key('commandBar')), findsOneWidget);
    expect(find.byKey(const Key('preview-close')), findsNothing);
    expect(find.byKey(const Key('preview-fit')), findsOneWidget);
    expect(find.text('Orbit'), findsOneWidget);
    expect(find.text('Walk'), findsOneWidget);
    expect(find.byTooltip('Colours of the layers'), findsOneWidget);
    await tester.tap(find.byKey(const Key('preview-colours')));
    await settle(tester);
    expect(tester.state<PlanPreviewState>(find.byType(PlanPreview)).viewport.planByLayer, isTrue);
    // Without a native viewport (widget tests) walking can't start: Orbit stays selected.
    await tester.tap(find.text('Walk'));
    await settle(tester);
    expect(tester.state<PlanPreviewState>(find.byType(PlanPreview)).walking, isFalse);
    // Draft mode has no preview; back in Plan it is still open.
    await tester.tap(find.text('Draft'));
    await settle(tester);
    expect(find.byKey(const Key('planPreview')), findsNothing);
    await tester.tap(find.text('Plan'));
    await settle(tester);
    expect(find.byKey(const Key('planPreview')), findsOneWidget);
    await tester.tap(find.byKey(const Key('toggle3d')));
    await settle(tester);
    expect(find.byKey(const Key('planPreview')), findsNothing);

    // A small window (macOS CI's is about this size): beside the preview the drawing's column
    // is under 200 px, and its command bar still fits, without the cursor readout.
    tester.view.physicalSize = const Size(800, 600);
    await settle(tester);
    await tester.tap(find.byKey(const Key('toggle3d')));
    await settle(tester);
    expect(find.byKey(const Key('planPreview')), findsOneWidget);
    expect(tester.getSize(find.byKey(const Key('commandBar'))).width, lessThan(250));
    expect(find.byKey(const Key('commandField')), findsOneWidget);
    expect(find.byKey(const Key('cursorReadout')), findsNothing);
    await tester.tap(find.byKey(const Key('toggle3d')));
    await settle(tester);

    // A phone: the preview takes the drawing's place, and Close brings it back.
    tester.view.physicalSize = const Size(390, 844);
    await settle(tester);
    await tester.tap(find.byKey(const Key('toggle3d')));
    await settle(tester);
    expect(find.byKey(const Key('planPreview')), findsOneWidget);
    expect(find.byKey(const Key('commandBar')), findsNothing);
    await tester.tap(find.byKey(const Key('preview-close')));
    await settle(tester);
    expect(find.byKey(const Key('planPreview')), findsNothing);
    expect(find.byKey(const Key('commandBar')), findsOneWidget);
  }, skip: engineSkip);

  testWidgets('the walk joystick reports where its knob is, and zero when let go', (tester) async {
    final seen = <Offset>[];
    await tester.pumpWidget(
      MaterialApp(
        localizationsDelegates: AppLocalizations.localizationsDelegates,
        home: Scaffold(
          body: Align(
            alignment: Alignment.topLeft,
            child: Joystick(onChanged: seen.add),
          ),
        ),
      ),
    );
    final gesture = await tester.startGesture(const Offset(56, 56));
    await gesture.moveBy(const Offset(0, -30));
    await gesture.moveBy(const Offset(0, -100)); // past the ring: held at its edge
    await tester.pump();
    expect(seen.last.dx, closeTo(0, 1e-9));
    expect(seen.last.dy, closeTo(-1, 1e-9));
    await gesture.up();
    await tester.pump();
    expect(seen.last, Offset.zero);
  });

  testWidgets('Draft mode on a phone: Draw sheet, keyboard toggle', (tester) async {
    final app = await start(tester, size: const Size(390, 844));
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.text('Draft'));
    await settle(tester);
    expect(find.byKey(const Key('commandField')), findsNothing);
    expect(find.byKey(const Key('cursorReadout')), findsOneWidget);
    await tester.tap(find.byKey(const Key('drawSheet')));
    await settle(tester);
    await tester.tap(find.byKey(const Key('tool-rectangle')));
    await settle(tester);
    expect(find.text('Rectangle: Specify first corner:'), findsOneWidget);
    await tester.tap(find.byKey(const Key('keyboardToggle')));
    await settle(tester);
    final field = find.byKey(const Key('commandField'));
    for (final p in ['0,0', '@30,20']) {
      await tester.enterText(field, p);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(tester);
    }
    final s = app.workspace.active!;
    expect(s.document.list('polyline'), hasLength(1));
    expect(s.document.getBool(s.document.list('polyline').single, 'closed'), isTrue);
  }, skip: engineSkip);
}
