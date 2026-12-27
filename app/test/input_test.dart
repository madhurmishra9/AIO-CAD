// SPDX-License-Identifier: GPL-3.0-or-later
// Gestures, menus and keys (M8). As widget_test.dart, it needs the engine and has no native viewport.
import 'dart:io';

import 'package:aio_cad/src/app.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/tools.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind, kSecondaryButton;
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'pumps.dart';
import 'support.dart';

void main() {
  final engineSkip = AiocadCore.instance == null;
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_input'));
  tearDown(() => root.deleteSync(recursive: true));

  Future<AiocadAppState> app(WidgetTester tester, {Size size = const Size(1280, 800), FakeFileDialogs? dialogs}) async {
    tester.view.physicalSize = size;
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final services = await tester.runAsync(() => testServices(root: root, dialogs: dialogs));
    await tester.pumpWidget(AiocadApp(services: services!));
    final app = tester.state<AiocadAppState>(find.byType(AiocadApp));
    app.workspace.presentJob = <T>(job, label) => job.result;
    await tester.runAsync(app.workspace.refreshLists);
    await settle(tester);
    return app;
  }

  Future<DocumentSession> drawing(WidgetTester tester, {Size size = const Size(1280, 800)}) async {
    final a = await app(tester, size: size);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    await tester.tap(find.text('Draft'));
    await settle(tester);
    return a.workspace.active!;
  }

  Finder view() => find.byType(DraftViewport);

  Future<void> rightClick(WidgetTester tester, Offset at) async {
    final g = await tester.startGesture(at, kind: PointerDeviceKind.mouse, buttons: kSecondaryButton);
    await g.up();
    await tabs(tester);
  }

  Future<void> choose(WidgetTester tester, String key) async {
    await tester.tap(find.byKey(Key(key)));
    await tabs(tester);
  }

  Future<void> press(WidgetTester tester, LogicalKeyboardKey key, {bool ctrl = true, bool shift = false}) async {
    if (ctrl) await tester.sendKeyDownEvent(LogicalKeyboardKey.controlLeft);
    if (shift) await tester.sendKeyDownEvent(LogicalKeyboardKey.shiftLeft);
    await tester.sendKeyEvent(key);
    if (shift) await tester.sendKeyUpEvent(LogicalKeyboardKey.shiftLeft);
    if (ctrl) await tester.sendKeyUpEvent(LogicalKeyboardKey.controlLeft);
    await tabs(tester);
  }

  testWidgets('a right click in the drawing: what can be done there, and with the selection', (tester) async {
    final s = await drawing(tester);
    final draft = tester.widget<DraftViewport>(view()).draft;
    final at = tester.getCenter(view());
    final ids = s.edit('circles', () => [for (var i = 0; i < 2; i++) s.document.createEntity('circle')]);
    await settle(tester);
    await rightClick(tester, at);
    expect(find.byKey(const Key('here-all')), findsOneWidget);
    expect(find.byKey(const Key('here-repeat')), findsNothing);
    expect(find.byKey(const Key('here-delete')), findsNothing);
    await choose(tester, 'here-undo');
    expect(s.document.list('circle'), isEmpty);
    s.redo();

    s.selection = ids;
    await settle(tester);
    await rightClick(tester, at);
    expect(find.byKey(const Key('here-properties')), findsNothing); // they are beside the drawing
    await choose(tester, 'here-group');
    expect(s.document.list('group'), hasLength(1));
    await rightClick(tester, at);
    expect(find.byKey(const Key('here-ungroup')), findsOneWidget);
    await choose(tester, 'here-move');
    expect(draft.tool!.kind, DraftToolKind.move);
    await rightClick(tester, at);
    expect(find.byKey(const Key('here-finish')), findsOneWidget);
    await choose(tester, 'here-cancel');
    expect(draft.tool, isNull);

    // The tool used last, and one with options.
    s.selection = const [];
    draft.start(DraftToolKind.polyline);
    draft
      ..submit('0,0')
      ..submit('100,0')
      ..submit('100,50');
    await settle(tester);
    await rightClick(tester, at);
    await choose(tester, 'here-option-Close');
    expect(s.document.getBool(s.document.list('polyline').single, 'closed'), isTrue);
    draft.escape();
    await rightClick(tester, at);
    await choose(tester, 'here-repeat');
    expect(draft.tool!.kind, DraftToolKind.polyline);
    draft.escape();

    // A drag with the right button pans.
    final g = await tester.startGesture(at, kind: PointerDeviceKind.mouse, buttons: kSecondaryButton);
    await g.moveBy(const Offset(40, 0));
    await g.up();
    await tabs(tester);
    expect(find.byKey(const Key('here-fit')), findsNothing);
  }, skip: engineSkip);

  testWidgets('cut, copy and paste: keys and menu, from one drawing to another', (tester) async {
    final a = await drawing(tester);
    final at = tester.getCenter(view());
    final ids = a.edit('circles', () => [for (var i = 0; i < 2; i++) a.document.createEntity('circle')]);
    await settle(tester);
    // Nothing is copied yet, and nothing selected.
    await press(tester, LogicalKeyboardKey.keyV);
    DraftController draft() => tester.widget<DraftViewport>(view()).draft;
    expect(draft().tool, isNull);
    await press(tester, LogicalKeyboardKey.keyC);
    expect(find.text('Select what to copy first'), findsOneWidget);
    a.selection = ids;
    await press(tester, LogicalKeyboardKey.keyC);
    expect(find.text('2 objects copied'), findsOneWidget);
    expect(a.document.undoLabel, 'circles');

    // Another drawing.
    await tester.tap(find.byTooltip('New'));
    await settle(tester);
    await tester.tap(find.text('Draft'));
    await settle(tester);
    final b = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace.active!;
    expect(b, isNot(a));
    await press(tester, LogicalKeyboardKey.keyV);
    expect(draft().tool!.kind, DraftToolKind.paste);
    draft().submit('0,0');
    await settle(tester);
    expect(b.document.list('circle'), hasLength(2));
    expect(b.selection, hasLength(2));

    // Cut one of them: one step, which undo takes back.
    b.selection = [b.selection.first];
    await press(tester, LogicalKeyboardKey.keyX);
    expect(b.document.list('circle'), hasLength(1));
    expect(b.document.undoLabel, 'Cut');
    await rightClick(tester, at);
    await choose(tester, 'here-paste');
    draft().submit('original');
    await settle(tester);
    expect(b.document.list('circle'), hasLength(2));
    await rightClick(tester, at);
    await choose(tester, 'here-clip');
    expect(find.text('1 object copied'), findsOneWidget);
    await rightClick(tester, at);
    await choose(tester, 'here-cut');
    expect(b.document.list('circle'), hasLength(1));

    // While a value is typed, the keys are the text field's.
    await tester.enterText(find.byKey(const Key('commandField')), '12');
    await press(tester, LogicalKeyboardKey.keyV);
    expect(draft().tool, isNull);
  }, skip: engineSkip);

  testWidgets('back to a drawing: what was selected in it still is', (tester) async {
    final a = await drawing(tester);
    a.selection = [a.edit('circle', () => a.document.createEntity('circle'))];
    final ws = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace;
    await tester.tap(find.byTooltip('New'));
    await settle(tester);
    await tester.tap(find.text('Draft'));
    await settle(tester);
    final b = ws.active!, draft = tester.widget<DraftViewport>(view()).draft;
    for (final running in [false, true]) {
      if (running) draft.start(DraftToolKind.line);
      ws.activate(a);
      await settle(tester);
      expect(tester.takeException(), isNull);
      expect(a.selection, hasLength(1));
      expect(draft.tool, isNull); // it was the other drawing's
      ws.activate(b);
      await settle(tester);
    }
  }, skip: engineSkip);

  testWidgets('a long press on a phone opens the menu; with a drag it is a selection box', (tester) async {
    final s = await drawing(tester, size: const Size(390, 844));
    final id = s.edit('circle', () => s.document.createEntity('circle'));
    s.selection = [id];
    await settle(tester);
    final at = tester.getCenter(view());
    var g = await tester.startGesture(at);
    await tester.pump(const Duration(milliseconds: 600));
    await g.up();
    await tabs(tester);
    await choose(tester, 'here-properties');
    expect(find.byKey(Key('prop-radius-$id')), findsOneWidget);
    await tester.tapAt(const Offset(200, 40));
    await tabs(tester);

    g = await tester.startGesture(at);
    await tester.pump(const Duration(milliseconds: 600));
    await g.moveBy(const Offset(60, 60));
    expect(tester.widget<DraftViewport>(view()).draft.box, isNotNull);
    await g.up();
    await tabs(tester);
    expect(find.byKey(const Key('here-fit')), findsNothing);
  }, skip: engineSkip);

  testWidgets('three fingers to the left undo, to the right redo, once each', (tester) async {
    final s = await drawing(tester, size: const Size(800, 1100));
    for (var i = 0; i < 3; i++) {
      s.edit('circle', () => s.document.createEntity('circle'));
    }
    await settle(tester);
    Future<void> swipe(int fingers, Offset by) async {
      final at = tester.getCenter(view());
      final all = [for (var i = 0; i < fingers; i++) await tester.startGesture(at + Offset(0, i * 60.0 - 60), pointer: 20 + i)];
      for (var step = 0; step < 10; step++) {
        for (final g in all) {
          await g.moveBy(by / 10);
        }
        await tester.pump(const Duration(milliseconds: 10));
      }
      for (final g in all) {
        await g.up();
      }
      await settle(tester);
    }

    int circles() => s.document.list('circle').length;
    await swipe(3, const Offset(-200, 10));
    expect(circles(), 2);
    await swipe(3, const Offset(-200, 0));
    expect(circles(), 1);
    await swipe(3, const Offset(200, 0));
    expect(circles(), 2);
    await swipe(2, const Offset(-200, 0));
    await swipe(3, const Offset(-20, 0));
    await swipe(3, const Offset(-120, 200));
    expect(circles(), 2);
  }, skip: engineSkip);

  testWidgets('keys: undo beside an empty command line, modes, all, and the list of keys', (tester) async {
    final s = await drawing(tester);
    final field = find.byKey(const Key('commandField'));
    final draft = tester.widget<DraftViewport>(view()).draft;
    s.edit('circle', () => s.document.createEntity('circle'));
    await settle(tester);
    await tester.tap(field);
    await settle(tester);
    await press(tester, LogicalKeyboardKey.keyZ);
    expect(s.document.list('circle'), isEmpty);
    await press(tester, LogicalKeyboardKey.keyZ, shift: true);
    expect(s.document.list('circle'), hasLength(1));
    // What is typed there has its own.
    await tester.enterText(field, '12');
    await press(tester, LogicalKeyboardKey.keyZ);
    expect(s.document.list('circle'), hasLength(1));
    await tester.enterText(field, '');
    expect(draft.tool, isNull);
    await press(tester, LogicalKeyboardKey.digit3);
    expect(s.mode, WorkMode.plan);
    await press(tester, LogicalKeyboardKey.digit1);
    expect(s.mode, WorkMode.part);
    await press(tester, LogicalKeyboardKey.f1, ctrl: false);
    expect(find.byKey(const Key('keysList')), findsOneWidget);
    expect(find.text('Ctrl+Shift+Z'), findsOneWidget);
    await tester.scrollUntilVisible(find.text('PL, PLINE, POLYLINE'), 400, scrollable: find.byType(Scrollable).last);
    expect(find.text('Polyline'), findsOneWidget);
  }, skip: engineSkip);

  testWidgets('documents on the device are renamed and deleted; recent files leave the list', (tester) async {
    final a = await app(tester, size: const Size(390, 844), dialogs: FakeFileDialogs(savesInAppStorage: true));
    final ws = a.workspace;
    await tester.runAsync(() async {
      for (final name in ['House', 'Shed']) {
        final doc = AiocadDocument.create(ws.core);
        await Directory(ws.services.documentsDir.path).create(recursive: true);
        await doc.save(ws.appStoragePath(name)).result;
        doc.dispose();
        await ws.services.recent.add(ws.appStoragePath(name));
      }
      await ws.refreshLists();
    });
    await settle(tester);
    expect(p.basename(ws.appStoragePath('../a/b')), '_a_b.aiocad');
    Future<void> menu(String name, String what) async {
      await tester.ensureVisible(find.byKey(Key('document-menu-$name')));
      await tester.longPress(find.descendant(of: find.byKey(Key('document-$name')), matching: find.text(name)));
      await tabs(tester);
      await choose(tester, 'document-$what');
    }

    await menu('Shed', 'rename');
    await tester.enterText(find.byType(TextField), 'House');
    await tester.tap(find.widgetWithText(FilledButton, 'Rename'));
    await tabs(tester);
    expect(find.textContaining('already a document called House'), findsOneWidget);
    tester.state<ScaffoldMessengerState>(find.byType(ScaffoldMessenger)).clearSnackBars();
    await menu('Shed', 'rename');
    await tester.enterText(find.byType(TextField), 'Barn');
    await tester.tap(find.widgetWithText(FilledButton, 'Rename'));
    await tabs(tester);
    expect({for (final f in ws.deviceDocuments) p.basename(f.path)}, {'House.aiocad', 'Barn.aiocad'});
    expect({for (final f in ws.recent) f.name}, {'House', 'Barn'});
    await menu('House', 'delete');
    await tester.tap(find.widgetWithText(FilledButton, 'Delete'));
    await tabs(tester);
    expect({for (final f in ws.deviceDocuments) p.basename(f.path)}, {'Barn.aiocad'});
    await choose(tester, 'recent-menu-Barn');
    await choose(tester, 'recent-forget');
    expect(ws.recent, isEmpty);
    expect(ws.deviceDocuments, hasLength(1));
  }, skip: engineSkip);
}
