// SPDX-License-Identifier: GPL-3.0-or-later
// The M4 constraint flow on every platform: a rough quadrilateral of four lines, squared up with
// automatic constraints, sized with driving dimensions (one from a variable), a conflicting
// constraint refused with the ones it clashes with named, a grip dragged as far as its constraints
// let it, the variable changed (one undo step moves the drawing), save, close and reopen with the
// constraints still at work. Where the platform has no viewport the objects are picked through the
// selection and the drag through the tool, and the log says so.
//
//   xvfb-run -a flutter test integration_test/constraint_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/constraint_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/constraint_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';
import 'dart:math' as math;

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/rule_tools.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../test/support.dart';

/// --dart-define=AIOCAD_TEST_PHONE=true runs the phone variant on a desktop.
const testPhone = bool.fromEnvironment('AIOCAD_TEST_PHONE');

/// --dart-define=AIOCAD_EXPECT_NO_VIEWPORT=true: the platform has no viewport (KNOWN_GAPS G13, G25).
const expectNoViewport = bool.fromEnvironment('AIOCAD_EXPECT_NO_VIEWPORT');

/// --dart-define=AIOCAD_SAVE_DRAWING_TO=PATH: also saves the constrained box there (desktop only).
/// That is how tests/fixtures/draft/constraints.aiocad, which the screenshot checks open, is made.
const saveDrawingTo = String.fromEnvironment('AIOCAD_SAVE_DRAWING_TO');

/// --dart-define=AIOCAD_SCREENSHOTS=true: holds the constrained drawing for a screenshot, as
/// plan_flow_test.dart does.
const screenshots = bool.fromEnvironment('AIOCAD_SCREENSHOTS');

double dist(Point2 a, Point2 b) => math.sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('constrain, size, refuse, drag, change a variable, save and reopen', (tester) async {
    expect(AiocadCore.instance, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    final mobile = testPhone || Platform.isAndroid || Platform.isIOS;
    if (testPhone) {
      tester.view.physicalSize = const Size(390, 844) * tester.view.devicePixelRatio;
      addTearDown(tester.view.resetPhysicalSize);
    }
    final root = Directory.systemTemp.createTempSync('aiocad_constraint_flow');
    addTearDown(() => root.deleteSync(recursive: true));
    final dialogs = FakeFileDialogs(savesInAppStorage: mobile);

    Future<void> settle([int rounds = 6]) async {
      for (var i = 0; i < rounds; i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    Future<void> waitFor(bool Function() done, String what, {int tenths = 150}) async {
      for (var i = 0; i < tenths && !done(); i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
      expect(done(), isTrue, reason: 'timed out waiting for $what');
    }

    final services = await testServices(root: root, dialogs: dialogs);
    await tester.pumpWidget(AiocadApp(services: services));
    await settle();
    final app = tester.state<AiocadAppState>(find.byType(AiocadApp));

    await tester.tap(find.byKey(const Key('newDocument')));
    await settle();
    await tester.tap(find.text('Draft'));
    await settle();
    var s = app.workspace.active!;
    final view = tester.widget<DraftViewport>(find.byType(DraftViewport));
    final d = view.draft, vp = view.viewport;

    Future<void> type(String text) async {
      final field = find.byKey(const Key('commandField'));
      if (field.evaluate().isEmpty) {
        await tester.tap(find.byKey(const Key('keyboardToggle'))); // phones: the command line on demand
        await settle();
      }
      final editable = tester.state<EditableTextState>(find.descendant(of: field, matching: find.byType(EditableText)));
      if (!editable.widget.focusNode.hasFocus) {
        await tester.tap(field);
        await settle(2);
      }
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(3);
    }

    // --- four lines, none of them quite straight, with ends that nearly meet
    for (final (a, b) in [
      ('0,0', '118,0.3'),
      ('118.2,0.1', '118,79.8'),
      ('117.9,80', '0.2,80.1'),
      ('0,79.9', '0.1,0.2'),
    ]) {
      await type('l');
      await type(a);
      await type(b);
      await type('');
    }
    final [bottom, right, top, left] = s.document.list('line');
    AiocadDocument doc() => s.document;
    Point2 at(int id, String end) => doc().getPoint(id, end);
    void expectBox(double width, double height, String what) {
      const eps = 1e-6;
      for (final (line, next) in [(bottom, right), (right, top), (top, left), (left, bottom)]) {
        expect(dist(at(line, 'end'), at(next, 'start')), lessThan(eps), reason: '$what: a corner is open');
      }
      expect((at(bottom, 'end').y - at(bottom, 'start').y).abs(), lessThan(eps), reason: '$what: the bottom is level');
      expect((at(left, 'end').x - at(left, 'start').x).abs(), lessThan(eps), reason: '$what: the left is upright');
      expect(dist(at(bottom, 'start'), at(bottom, 'end')), closeTo(width, eps), reason: '$what: width');
      expect(dist(at(right, 'start'), at(right, 'end')), closeTo(height, eps), reason: '$what: height');
    }

    final hasViewport = vp.isReady && vp.error == null;
    if (expectNoViewport) expect(hasViewport, isFalse, reason: 'this platform was expected to have no viewport');
    if (hasViewport) {
      await waitFor(() {
        vp.fitAll();
        final v = vp.view2d.value;
        return (v.worldToScreen(const Point2(118, 80)) - v.worldToScreen(Point2.zero)).distance > 100;
      }, 'the lines in view');
    }

    // --- squared up: the corners join, and the sides become level and upright
    d.select([bottom, right, top, left]);
    await settle();
    await type('gcauto');
    // The dialog lists what it found, to add all or some of it.
    await waitFor(() {
      final add = find.byKey(const Key('rulesAdd')).evaluate();
      return add.isNotEmpty && (add.single.widget as ButtonStyleButton).enabled;
    }, 'what was found in the lines');
    await tester.tap(find.byKey(const Key('rulesAdd')));
    await waitFor(() => doc().list('constraint').isNotEmpty, 'the constraints found in the lines');
    await settle();
    final rules = doc().list('constraint').length;
    expect(rules, greaterThanOrEqualTo(7), reason: 'four corners and at least three directions');
    if (d.tool != null) d.escape();

    // --- the corner stays where it is
    d.select([]);
    await type('gcf');
    expect(d.tool, isA<RuleTool>());
    if (hasViewport) {
      final on = vp.view2d.value.worldToScreen(at(bottom, 'start')) + const Offset(3, 0);
      await waitFor(() => vp.pickAt(on, radius: 6) != 0, 'the corner under the cursor');
      await tester.tapAt(tester.getTopLeft(find.byType(DraftViewport)) + on, kind: PointerDeviceKind.mouse);
    } else {
      d.tool!.pickEntity(bottom, at(bottom, 'start'));
      d.enter();
    }
    await settle();
    expect([for (final id in doc().list('constraint')) doc().getString(id, 'kind')], contains('fixed'), reason: 'message: ${d.message}');
    if (d.tool != null) d.escape();
    await settle();
    final corner = at(bottom, 'start');

    // --- the width, with a dimension typed at once
    Future<void> tapChip(String key) async {
      await waitFor(() => find.byKey(Key(key)).evaluate().isNotEmpty, key);
      await tester.ensureVisible(find.byKey(Key(key)));
      await settle(2);
      await tester.tap(find.byKey(Key(key)));
      await settle();
    }

    d.select([bottom]);
    await settle();
    await tapChip('constrain-length');
    await type('60,-15');
    await type('120');
    final width = doc().list('dimension').single;
    expect(doc().getBool(width, 'driving'), isTrue);

    // --- the height from a variable
    s.edit('height', () {
      final v = doc().createEntity('variable', name: 'h');
      doc().setString(v, 'expression', '90');
    });
    d.select([right]);
    await settle();
    await tapChip('constrain-length');
    await type('135,40');
    await type('h');
    final height = doc().list('dimension').last;
    expect(doc().getExpression(height, 'length'), 'h');
    expectBox(120, 90, 'sized');

    // --- everything is held: the state says so
    await waitFor(() => find.byKey(const Key('rulesState')).evaluate().isNotEmpty, 'the state of the constraints');
    await waitFor(
      () => tester.widget<Text>(find.byKey(const Key('rulesState'))).data != 'DOF 1',
      'the state after the last edit',
    );
    final state = tester.widget<Text>(find.byKey(const Key('rulesState'))).data;
    expect(state, 'Fully constrained');

    // --- a constraint that can't hold is refused, and says what it clashes with
    final before = doc().revision;
    d.select([bottom, right]);
    await settle();
    await tapChip('constrain-equal');
    expect(doc().revision, before, reason: 'a refused constraint changes nothing');
    expect(d.refusedBy, isNotEmpty);
    expect(d.refusedBy, containsAll([width, height]));
    expect(d.message, contains('120'));

    Future<void> holdForScreenshot(String name) async {
      if (!screenshots) return;
      final marker = File(p.join(root.path, 'aiocad_shot'))..writeAsStringSync(name, flush: true);
      for (var i = 0; i < 200 && marker.existsSync(); i++) {
        await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
        await tester.pump();
      }
      if (marker.existsSync()) {
        marker.deleteSync();
        // ignore: avoid_print
        print('AIOCAD_SHOT $name: nobody took the screenshot');
      }
    }

    d.select([]);
    if (hasViewport) vp.fitAll();
    await settle();
    if (saveDrawingTo.isNotEmpty) File(saveDrawingTo).writeAsBytesSync((await doc().serialize().result).bytes);
    await holdForScreenshot('constraints');

    // --- without its width, the box is still a box: dragging a corner changes only the width
    s.erase('Erase', [width]);
    await settle();
    d.select([right]);
    await settle();
    if (hasViewport) {
      final origin = tester.getTopLeft(find.byType(DraftViewport));
      Offset on(Point2 w) => origin + vp.view2d.value.worldToScreen(w);
      final from = on(at(right, 'end')), to = on(Point2(at(right, 'end').x - 20, at(right, 'end').y + 15));
      final g = await tester.startGesture(from, kind: PointerDeviceKind.mouse);
      await tester.pump();
      for (var i = 1; i <= 8; i++) {
        await g.moveTo(Offset.lerp(from, to, i / 8)!);
        await tester.pump(const Duration(milliseconds: 30));
      }
      await g.up();
    } else {
      final drag = RuleDrag(doc(), right, 'end', tolerance: 0.1);
      drag.move(Point2(at(right, 'end').x - 20, at(right, 'end').y + 15));
      await waitFor(() => drag.outline.isNotEmpty, 'the drag');
      s.edit('Stretch', drag.apply);
      drag.dispose();
    }
    await settle();
    final dragged = dist(at(bottom, 'start'), at(bottom, 'end'));
    expect(dragged, closeTo(100, hasViewport ? 2 : 1e-6));
    expectBox(dragged, 90, 'dragged');
    expect(dist(at(bottom, 'start'), corner), lessThan(1e-6), reason: 'the fixed corner stays');

    // --- the variable: one step for the variable and the drawing, undone together
    final h = doc().list('variable').singleWhere((id) => doc().entityName(id) == 'h');
    s.edit('h', () => doc().setString(h, 'expression', '2 * 35 + 5'));
    await settle();
    expectBox(dragged, 75, 'with a new height');
    await tester.tap(find.byKey(const Key('undo')));
    await settle();
    expectBox(dragged, 90, 'undone');
    await tester.tap(find.byKey(const Key('redo')));
    await settle();
    expectBox(dragged, 75, 'redone');

    // --- save, close, reopen; the constraints are still at work
    if (mobile) {
      await tester.tap(find.byKey(const Key('save')));
      await settle();
      await tester.enterText(
        find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
        'box',
      );
      await tester.tap(find.byKey(const Key('askTextOk')));
    } else {
      dialogs.nextSavePath = p.join(root.path, 'box.aiocad');
      await tester.tap(find.byKey(const Key('save')));
    }
    await waitFor(() => !s.isDirty, 'the save');
    await tester.tap(find.byKey(const Key('menu')));
    await settle(4);
    await tester.tap(find.byKey(const Key('menu-close')));
    await settle();
    expect(app.workspace.sessions, isEmpty);
    await waitFor(() => find.text('box').evaluate().isNotEmpty, 'the recent file');
    await tester.tap(find.text('box').first);
    await waitFor(() => app.workspace.active != null, 'the reopened document');
    s = app.workspace.active!;
    expectBox(dragged, 75, 'reopened');
    s.edit('h', () => doc().setString(h, 'expression', '50'));
    await settle();
    expectBox(dragged, 50, 'changed after reopening');

    // ignore: avoid_print
    print(
      'AIOCAD_M4 constraint flow passed (${mobile ? 'app storage' : 'file dialogs'}, '
      '${hasViewport ? 'dragged with the mouse' : 'no viewport: dragged through the engine'})',
    );
    await tester.pumpWidget(const SizedBox());
  });
}
