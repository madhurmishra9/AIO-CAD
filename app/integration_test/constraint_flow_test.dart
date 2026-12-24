// SPDX-License-Identifier: GPL-3.0-or-later
// The M4 constraint flow on every platform: a 120 x 80 mounting plate from four rough lines, squared
// up with automatic constraints, with 8 mm corners and four equal, symmetric holes whose distance
// from the edges is the variable `margin`. A size that can't hold is refused, naming what is in its
// way; the variable moves every hole (one undo step); a corner dragged without the plate's width
// changes only that; saved, closed and reopened, the constraints are still at work. Where the
// platform has no viewport, objects are picked and dragged through the engine, and the log says so.
//
//   xvfb-run -a flutter test integration_test/constraint_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/constraint_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/constraint_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';
import 'dart:math' as math;

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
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

/// --dart-define=AIOCAD_SAVE_DRAWING_TO=PATH: also saves the constrained plate there (desktop only).
/// That is how tests/fixtures/draft/constraints.aiocad, which the screenshot checks open, is made.
const saveDrawingTo = String.fromEnvironment('AIOCAD_SAVE_DRAWING_TO');

/// --dart-define=AIOCAD_SCREENSHOTS=true: holds the constrained drawing for a screenshot, as
/// plan_flow_test.dart does.
const screenshots = bool.fromEnvironment('AIOCAD_SCREENSHOTS');

double dist(Point2 a, Point2 b) => math.sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a mounting plate: constrain, size, refuse, drag, change a variable, save and reopen', (tester) async {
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
    Point2 at(int id, String part) => doc().anchorPoint(Anchor(id, part));
    double radius(int id) => doc().getNumber(id, 'radius');

    final hasViewport = vp.isReady && vp.error == null;
    if (expectNoViewport) expect(hasViewport, isFalse, reason: 'this platform was expected to have no viewport');
    if (hasViewport) {
      await waitFor(() {
        vp.fitAll();
        final v = vp.view2d.value;
        return (v.worldToScreen(const Point2(118, 80)) - v.worldToScreen(Point2.zero)).distance > 100;
      }, 'the lines in view');
    }

    /// Picks an object for the tool that runs: a click on it.
    Future<void> pick(int id, Point2 on) async {
      if (hasViewport) {
        final screen = vp.view2d.value.worldToScreen(on);
        await waitFor(() => vp.pickAt(screen, radius: 6) == id, 'object $id under the cursor at $on');
        await tester.tapAt(tester.getTopLeft(find.byType(DraftViewport)) + screen, kind: PointerDeviceKind.mouse);
      } else {
        d.tool!.pickEntity(id, on);
        if (d.tool!.done) d.enter();
      }
      await settle(3);
    }

    Point2 along(int line, double t) {
      final a = at(line, 'start'), b = at(line, 'end');
      return Point2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
    }

    Point2 rim(int circle) => Point2(at(circle, 'centre').x - radius(circle), at(circle, 'centre').y);

    Future<void> command(String text) async {
      if (d.tool != null) d.escape();
      d.select([]); // with objects selected, a constraint command is for those
      await settle(2);
      await type(text);
      expect(d.tool, isNotNull, reason: text);
    }

    Future<void> tapChip(List<int> on, String key) async {
      if (d.tool != null) d.escape();
      d.select(on);
      await settle();
      await waitFor(() => find.byKey(Key(key)).evaluate().isNotEmpty, key);
      await tester.ensureVisible(find.byKey(Key(key)));
      await settle(2);
      await tester.tap(find.byKey(Key(key)));
      await settle();
    }

    /// A driving dimension through its chip: where its line goes, then its size.
    Future<int> size(List<int> on, String chip, String place, String value) async {
      await tapChip(on, chip);
      await type(place);
      await type(value);
      final dim = doc().list('dimension').last;
      expect(d.message, isNull, reason: '$chip = $value');
      expect(doc().getBool(dim, 'driving'), isTrue, reason: '$chip = $value');
      return dim;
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
    expect(doc().list('constraint').length, greaterThanOrEqualTo(7), reason: 'four corners, three directions or more');

    // --- rounded corners, which stay joined and tangent
    await command('f');
    await type('r');
    await type('8');
    for (final (a, b, ta, tb) in [
      (bottom, right, 0.7, 0.3),
      (right, top, 0.7, 0.3),
      (top, left, 0.7, 0.3),
      (left, bottom, 0.7, 0.3),
    ]) {
      if (d.tool == null) await command('f');
      await pick(a, along(a, ta));
      await pick(b, along(b, tb));
    }
    final arcs = doc().list('arc');
    expect(arcs, hasLength(4));

    // --- the plate: its place, its size and one radius for the corners
    await command('gcf');
    await pick(bottom, along(bottom, 0.1));
    expect([for (final id in doc().list('constraint')) doc().getString(id, 'kind')], contains('fixed'));
    final width = await size([left, right], 'constrain-distance', '60,-15', '120');
    await size([bottom, top], 'constrain-distance', '135,40', '80');
    await tapChip(arcs, 'constrain-equal');
    await size([arcs.first], 'constrain-radius', '125,-8', '8');

    // --- centre lines, from the middle of a side to the middle of the opposite one
    Future<int> line(String a, String b) async {
      await command('l');
      await type(a);
      await type(b);
      await type('');
      return doc().list('line').last;
    }

    final upright = await line('57,3', '62,77'), level = await line('3,42', '117,39');
    for (final (axis, first, second) in [(upright, bottom, top), (level, left, right)]) {
      for (final (end, side) in [(0.15, first), (0.85, second)]) {
        await command('gcmid');
        await pick(axis, along(axis, end));
        await pick(side, along(side, 0.3));
      }
    }

    // --- four holes, put down by eye
    for (final (centre, r) in [('17,14', '4'), ('104,16', '5'), ('103,63', '6'), ('15,66', '5')]) {
      await command('c');
      await type(centre);
      await type(r);
    }
    final [h1, h2, h3, h4] = doc().list('circle');
    if (hasViewport) {
      vp.fitAll();
      await settle();
    }
    await tapChip([h1, h2, h3, h4], 'constrain-equal');
    await size([h1], 'constrain-diameter', '30,30', '10');
    for (final (a, b, axis) in [(h1, h2, upright), (h1, h4, level), (h4, h3, upright)]) {
      await command('gcsym');
      await pick(a, rim(a));
      await pick(b, rim(b));
      await pick(axis, along(axis, 0.75));
    }

    // --- both of the first hole's distances from the edges are the variable `margin`
    final margin = s.edit('margin', () {
      final v = doc().createEntity('variable', name: 'margin');
      doc().setString(v, 'expression', '15');
      return v;
    });
    final inX = await size([h1, left], 'constrain-distance', '8,30', 'margin');
    await size([h1, bottom], 'constrain-distance', '30,8', 'margin');
    expect(doc().getExpression(inX, 'length'), 'margin');

    void expectPlate(double w, double m, String what) {
      const h = 80.0, eps = 1e-6;
      final x0 = at(left, 'start').x, y0 = at(bottom, 'start').y;
      void near(Point2 p, double x, double y, String which) =>
          expect(dist(p, Point2(x0 + x, y0 + y)), lessThan(eps), reason: '$what: $which is at $p');
      near(at(bottom, 'start'), 8, 0, 'the bottom');
      near(at(bottom, 'end'), w - 8, 0, 'the bottom');
      near(at(right, 'start'), w, 8, 'the right');
      near(at(right, 'end'), w, h - 8, 'the right');
      near(at(top, 'start'), w - 8, h, 'the top');
      near(at(top, 'end'), 8, h, 'the top');
      near(at(left, 'start'), 0, h - 8, 'the left');
      near(at(left, 'end'), 0, 8, 'the left');
      for (final arc in arcs) {
        expect(radius(arc), closeTo(8, eps), reason: '$what: a corner');
      }
      for (final (hole, x, y) in [(h1, m, m), (h2, w - m, m), (h3, w - m, h - m), (h4, m, h - m)]) {
        near(at(hole, 'centre'), x, y, 'a hole');
        expect(radius(hole), closeTo(5, eps), reason: '$what: a hole');
      }
    }

    expectPlate(120, 15, 'sized');
    final corner = at(bottom, 'start');

    // --- nothing can move any more, and the chip says so
    String? state() {
      final text = find.byKey(const Key('rulesState')).evaluate();
      return text.isEmpty ? null : (text.single.widget as Text).data;
    }

    await waitFor(() => state() == 'Fully constrained', 'the state to be "Fully constrained", not ${state()}');

    // --- the distance between two holes follows from the rest: it's offered as a reference
    await tapChip([h1, h2], 'constrain-distance');
    final dims = doc().list('dimension').length;
    await type('60,25');
    expect(doc().list('dimension'), hasLength(dims));
    expect(d.message, isNotNull);
    await type('Reference');
    expect(doc().list('dimension'), hasLength(dims + 1), reason: d.message);

    // --- a size for it that can't hold: refused, naming what is in its way; nothing moves
    await type('100');
    expect(d.refusedBy, contains(width));
    expect(d.message, contains('120'));
    expectPlate(120, 15, 'after the refusal');
    final spare = doc().list('dimension').last;
    expect(doc().getBool(spare, 'driving'), isFalse, reason: 'it only measures');
    expect(doc().dimensionText(spare).text, '90');
    if (d.tool != null) d.escape();

    // --- the variable moves every hole, in one undo step
    s.edit('margin', () => doc().setString(margin, 'expression', '2 * 10 + 5'));
    await settle();
    expectPlate(120, 25, 'with a new margin');
    expect(doc().dimensionText(spare).text, '70');
    await tester.tap(find.byKey(const Key('undo')));
    await settle();
    expectPlate(120, 15, 'undone');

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

    // --- without its width, dragging a corner changes only that, and the holes keep their margins
    s.erase('Erase', [width]);
    await settle();
    d.select([bottom]);
    await settle();
    final grip = at(bottom, 'end'), target = Point2(grip.x - 20, grip.y + 15);
    if (hasViewport) {
      final origin = tester.getTopLeft(find.byType(DraftViewport));
      final from = origin + vp.view2d.value.worldToScreen(grip), to = origin + vp.view2d.value.worldToScreen(target);
      final g = await tester.startGesture(from, kind: PointerDeviceKind.mouse);
      await tester.pump();
      for (var i = 1; i <= 8; i++) {
        await g.moveTo(Offset.lerp(from, to, i / 8)!);
        await tester.pump(const Duration(milliseconds: 30));
      }
      await g.up();
    } else {
      final drag = RuleDrag(doc(), bottom, 'end', tolerance: 0.1);
      drag.move(target);
      await waitFor(() => drag.outline.isNotEmpty, 'the drag');
      s.edit('Stretch', drag.apply);
      drag.dispose();
    }
    await waitFor(() => (at(right, 'start').x - at(left, 'start').x - 120).abs() > 1, 'the drag to end');
    final dragged = at(right, 'start').x - at(left, 'start').x;
    expect(dragged, closeTo(100, hasViewport ? 4 : 1e-6));
    expectPlate(dragged, 15, 'dragged');
    expect(dist(at(bottom, 'start'), corner), lessThan(1e-6), reason: 'the fixed corner stays');
    await tester.tap(find.byKey(const Key('undo')));
    await settle();
    expectPlate(120, 15, 'the drag undone');
    await tester.tap(find.byKey(const Key('redo')));
    await settle();
    expectPlate(dragged, 15, 'the drag redone');

    // --- save, close, reopen; the constraints are still at work
    if (mobile) {
      await tester.tap(find.byKey(const Key('save')));
      await settle();
      await tester.enterText(
        find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
        'plate',
      );
      await tester.tap(find.byKey(const Key('askTextOk')));
    } else {
      dialogs.nextSavePath = p.join(root.path, 'plate.aiocad');
      await tester.tap(find.byKey(const Key('save')));
    }
    await waitFor(() => !s.isDirty, 'the save');
    await tester.tap(find.byKey(const Key('menu')));
    await settle(4);
    await tester.ensureVisible(find.byKey(const Key('menu-close'))); // it scrolls on small screens
    await tester.pump();
    await tester.tap(find.byKey(const Key('menu-close')));
    await settle();
    expect(app.workspace.sessions, isEmpty);
    await waitFor(() => find.text('plate').evaluate().isNotEmpty, 'the recent file');
    await tester.tap(find.text('plate').first);
    await waitFor(() => app.workspace.active != null, 'the reopened document');
    s = app.workspace.active!;
    expectPlate(dragged, 15, 'reopened');
    s.edit('margin', () => doc().setString(margin, 'expression', '20'));
    await settle();
    // Without a width, either the holes or the plate's right side may move.
    final reopened = at(right, 'start').x - at(left, 'start').x;
    expect(reopened, closeTo(dragged, 5 + 1e-6));
    expectPlate(reopened, 20, 'changed after reopening');

    // ignore: avoid_print
    print(
      'AIOCAD_M4 constraint flow passed (${mobile ? 'app storage' : 'file dialogs'}, '
      '${hasViewport ? 'picked and dragged with the mouse' : 'no viewport: picked and dragged through the engine'})',
    );
    await tester.pumpWidget(const SizedBox());
  });
}
