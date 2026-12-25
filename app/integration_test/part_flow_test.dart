// SPDX-License-Identifier: GPL-3.0-or-later
// The M5 part flow on every platform. First: a sketch on the top of a box, with an edge of the box
// taken into it, which then follows the box; its circle pulled through the box as a hole; an edge
// rounded. Then acceptance test 2: an enclosure of 120 x 80 x 40 mm with 2 mm walls, bosses, a fan
// cut-out and rounded corners; its walls changed through a variable; a rounding that can't be; the
// rollback bar; saved, opened again and exported. Where the platform has no viewport, faces and
// edges are picked by name, and the log says so.
//
//   xvfb-run -a flutter test integration_test/part_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/part_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/part_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aio_cad/src/part/feature_editor.dart';
import 'package:aio_cad/src/part/feature_ui.dart';
import 'package:aio_cad/src/part/part_controller.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../test/support.dart';
import 'enclosure_corners.dart';

/// --dart-define=AIOCAD_TEST_PHONE=true runs the phone variant on a desktop;
/// AIOCAD_TEST_PHONE_SMALL=true as well, with a screen as small as that of CI's Android emulator.
const testPhone = bool.fromEnvironment('AIOCAD_TEST_PHONE');
const testPhoneSmall = bool.fromEnvironment('AIOCAD_TEST_PHONE_SMALL');

/// --dart-define=AIOCAD_EXPECT_NO_VIEWPORT=true: the platform has no viewport (KNOWN_GAPS G13, G25).
const expectNoViewport = bool.fromEnvironment('AIOCAD_EXPECT_NO_VIEWPORT');

/// The app with a new, empty document, and ways to look at it and tap in it.
class Flow {
  Flow._(this.tester, this.app, this.dialogs, this.root);

  static Future<Flow> start(WidgetTester tester) async {
    expect(AiocadCore.instance, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    final mobile = testPhone || Platform.isAndroid || Platform.isIOS;
    if (testPhone) {
      tester.view.physicalSize = (testPhoneSmall ? const Size(320, 640) : const Size(390, 844)) * tester.view.devicePixelRatio;
      if (testPhoneSmall) {
        // Its status and navigation bars.
        final bars = FakeViewPadding(top: 24 * tester.view.devicePixelRatio, bottom: 48 * tester.view.devicePixelRatio);
        tester.view
          ..padding = bars
          ..viewPadding = bars;
      }
      addTearDown(tester.view.reset);
    }
    final root = Directory.systemTemp.createTempSync('aiocad_part_flow');
    addTearDown(() => root.deleteSync(recursive: true));
    final dialogs = FakeFileDialogs(savesInAppStorage: mobile);
    final services = await testServices(root: root, dialogs: dialogs);
    await tester.pumpWidget(AiocadApp(services: services));
    for (var i = 0; i < 6; i++) {
      await tester.pump(const Duration(milliseconds: 100));
    }
    final flow = Flow._(tester, tester.state<AiocadAppState>(find.byType(AiocadApp)), dialogs, root);
    await flow.tap('newDocument');
    await flow.waitFor(() => flow.vp.isReady || flow.vp.error != null, 'the viewport');
    if (expectNoViewport) expect(flow.hasViewport, isFalse, reason: 'this platform was expected to have no viewport');
    if (!flow.hasViewport) debugPrint('part_flow: no viewport here (${flow.vp.error}); faces are picked by name');
    return flow;
  }

  final WidgetTester tester;
  final AiocadAppState app;
  final FakeFileDialogs dialogs;
  final Directory root;

  DocumentSession get s => app.workspace.active!;
  AiocadDocument get doc => s.document;
  Finder get view => find.byType(AiocadViewport);
  AiocadViewportController get vp => tester.widget<AiocadViewport>(view).controller!;
  bool get hasViewport => vp.error == null;
  PartController get part => tester.widget<FeatureOffers>(find.byType(FeatureOffers)).part;

  Future<void> settle([int rounds = 6]) async {
    for (var i = 0; i < rounds; i++) {
      await tester.pump(const Duration(milliseconds: 100));
    }
  }

  Future<void> waitFor(bool Function() done, String what, {int tenths = 200}) async {
    for (var i = 0; i < tenths && !done(); i++) {
      await tester.pump(const Duration(milliseconds: 100));
    }
    expect(done(), isTrue, reason: 'timed out waiting for $what');
  }

  Future<void> built() => waitFor(() => !doc.partBusy, 'the solids');

  Future<void> tap(String key) async {
    final target = find.byKey(Key(key));
    if (target.evaluate().length == 1 && target.hitTestable().evaluate().isEmpty) {
      await tester.ensureVisible(target); // menus and panels scroll on small screens
      await tester.pump();
    }
    await tester.tap(target);
    await settle();
  }

  /// Where a point of the part shows, once `what` is what a click there finds.
  Future<Offset> shows(Point3 p, String name) async {
    var at = await _find(p, name);
    // Under one of the view's buttons, on a small screen: moved out from there.
    for (var i = 0; i < 3 && !_free(at); i++) {
      vp.pan(const Offset(-50, 0));
      await settle();
      at = await _find(p, name);
    }
    expect(_free(at), isTrue, reason: '$name is covered at $at');
    return at;
  }

  bool _free(Offset at) =>
      tester.hitTestOnBinding(at).path.any((e) => e.target == tester.renderObject(view));

  Future<Offset> _find(Point3 p, String name) async {
    Offset? at;
    await waitFor(() {
      at = vp.camera?.project(p);
      return at != null &&
          (Offset.zero & tester.getSize(view)).contains(at!) &&
          vp.pick3d(at!, radius: 4).any((h) => h.ref.name == name);
    }, '$name under the cursor');
    return tester.getTopLeft(view) + at!;
  }

  /// Selects a face or edge by a tap at a point of it; what is behind something else from the list
  /// that a long press gives.
  Future<void> pick(ShapeRef ref, Point3 p, {bool add = false}) async {
    if (!hasViewport) {
      part.selectAt(ref, add: add);
      return settle();
    }
    if (part.several != add) await tap('selectSeveral');
    final at = await shows(p, ref.name);
    final all = part.allAt(at - tester.getTopLeft(view), radius: 14);
    if (vp.pick3d(at - tester.getTopLeft(view), radius: 14).first.ref == ref) {
      await tester.tapAt(at);
      await settle();
    } else {
      // Opening the list ends the touch with a cancel event that Flutter makes itself. This binding
      // drops it as the device's own unless told not to, and the view would then ignore all taps.
      final binding = tester.binding as LiveTestWidgetsFlutterBinding;
      binding.shouldPropagateDevicePointerEvents = true;
      await tester.longPressAt(at);
      await settle();
      binding.shouldPropagateDevicePointerEvents = false;
      await tap('here-${all.indexOf(ref)}');
    }
    expect(part.shapes, contains(ref));
  }

  // Phones show the panels in sheets, wider screens as tabs beside the view.
  bool get phone => find.byKey(const Key('layersSheet')).evaluate().isNotEmpty;
  Future<void> showPanel(String tab) async {
    if (phone) {
      await tap(switch (tab) {
        'propertiesTab' => 'propertiesSheet',
        'objectsTab' => 'objectsSheet',
        _ => 'layersSheet',
      });
      if (tab != 'variablesTab') return;
    }
    await tap(tab);
  }

  Future<void> hidePanel() async {
    if (!phone) return;
    Navigator.of(tester.element(find.byType(BottomSheet))).pop();
    await settle(8);
  }

  /// Types a value into a field of the feature bar.
  Future<void> field(int step, String prop, String value) async {
    final f = find.byKey(Key('prop-$prop-$step'));
    await tester.ensureVisible(f);
    await tester.enterText(f, value);
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle();
    await built();
  }

  /// Picks from one of the feature bar's lists.
  Future<void> choose(String name, String value) async {
    final list = find.byWidgetPredicate((w) => switch (w.key) {
      ValueKey<(String, String, String)>(:final value) => value.$2 == name,
      _ => false,
    });
    await tester.ensureVisible(list); // the bar scrolls on small screens
    await settle();
    await tester.tap(list);
    await settle();
    await tester.tap(find.byKey(Key('feature-$name-$value')).last);
    await settle();
    await built();
  }

  Future<int> offer(String kind) async {
    await tap('offer-$kind');
    await waitFor(() => part.editor.active, 'the $kind');
    await built();
    return part.editor.step;
  }

  Future<void> featureDone() async {
    await tap('featureDone');
    await waitFor(() => !part.editor.active, 'the end of the feature');
    await built();
  }
}

/// --dart-define=AIOCAD_SAVE_PART_TO=DIR: also copies the enclosure's file and exports there (desktop
/// only): CI reads the exports back, and tests/fixtures/part/enclosure.aiocad is made this way.
const savePartTo = String.fromEnvironment('AIOCAD_SAVE_PART_TO');

/// --dart-define=AIOCAD_SCREENSHOTS=true: holds the screen at the finished enclosure until a watcher
/// has taken a screenshot (see plan_flow_test.dart).
const screenshots = bool.fromEnvironment('AIOCAD_SCREENSHOTS');

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a sketch on a box: pick the face, project an edge, finish, change the box', (tester) async {
    final f = await Flow.start(tester);
    final Flow(:s, :doc, :view, :hasViewport, :settle, :waitFor, :shows) = f;
    AiocadViewportController vp() => f.vp;

    // --- a box, and its top
    await tester.tap(find.byKey(const Key('addBox')));
    await waitFor(() => s.bodies.isNotEmpty && !doc.partBusy, 'the box');
    final box = s.bodies.single;
    final [base, extrude] = doc.steps;
    final outline = doc.listIn('polyline', base).single;
    final top = ShapeRef(kind: 'face', of: box, name: '$extrude/end');
    final back = (['$extrude/$outline:s2', '$extrude/end']..sort()).join('&'); // at y = 80

    if (hasViewport) {
      final at = await shows((x: 60, y: 40, z: 40), top.name);
      await tester.tapAt(at, kind: PointerDeviceKind.mouse);
      await settle();
      await tester.tap(find.byKey(const Key('newSketch')));
      await waitFor(() => s.sketch != 0, 'the sketch');
    } else {
      s.addSketch('Sketch', face: top);
    }
    await settle();
    final sketch = s.sketch;
    expect(doc.getShapes(sketch, 'face').single.name, top.name);
    expect(find.byKey(const Key('finishSketch')), findsOneWidget);
    await waitFor(() => !doc.partBusy, 'the sketch on its face');
    expect(doc.partState.step(sketch)!.status, StepStatus.built);

    // --- the back edge, taken into the sketch
    final d = tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;
    d.submit('project');
    await settle();
    if (hasViewport) {
      expect(vp().camera!.parallel, isTrue);
      final at = await shows((x: 60, y: 80, z: 40), back);
      await tester.tapAt(at, kind: PointerDeviceKind.mouse);
    } else {
      d.tool!.pickShape(ShapeRef(kind: 'edge', of: box, name: back));
    }
    await settle();
    expect(d.message, isNull);
    await waitFor(() => s.here('line').isNotEmpty, 'the projected edge');
    final line = s.here('line').single;
    expect(doc.getPoint(line, 'start').y, closeTo(80, 1e-9));
    d.escape();

    // --- a circle drawn on it, and back to the part
    d
      ..submit('circle')
      ..submit('60,40')
      ..submit('12');
    await settle();
    expect(s.here('circle'), hasLength(1));
    d.escape();
    await tester.tap(find.byKey(const Key('finishSketch')));
    await settle();
    expect(s.sketch, 0);
    expect(s.selected, sketch);
    if (hasViewport) {
      await waitFor(() => !(vp().camera?.parallel ?? true), 'the 3D view');
      expect(vp().mode2d, isFalse);
    }

    // --- the edge follows the box
    s.setLength('Depth', boxPart(doc, box, 'depth'), 'length', 100);
    await waitFor(() => !doc.partBusy && (doc.getPoint(line, 'start').y - 100).abs() < 1e-6, 'the edge to follow');
    s.undo();
    await waitFor(() => !doc.partBusy && (doc.getPoint(line, 'start').y - 80).abs() < 1e-6, 'the edge to go back');

    // --- the circle cuts a hole: extruded, its handle pulled down through the top
    final part = tester.widget<FeatureOffers>(find.byType(FeatureOffers)).part, editor = part.editor;
    s.selected = sketch;
    await settle();
    await tester.tap(find.byKey(const Key('offer-extrude')));
    await waitFor(() => editor.active && !doc.partBusy, 'the extrude');
    final hole = editor.step;
    expect(doc.getString(hole, 'result'), 'add');
    expect(doc.getRef(hole, 'body').id, box);
    if (hasViewport) {
      final handle = find.byKey(const Key('featureHandle'));
      await waitFor(() => handle.evaluate().isNotEmpty, 'the handle');
      await settle();
      final camera = vp().camera!, h = editor.handle!;
      // To a length that is a round one on small screens too, where a few pixels are 10 mm.
      final pull = camera.project(h.at(-20))! - camera.project(h.at(10))!;
      // In steps, as a finger does.
      final g = await tester.startGesture(tester.getCenter(handle));
      for (var i = 0; i < 10; i++) {
        await g.moveBy(pull / 10);
        await tester.pump(const Duration(milliseconds: 30));
      }
      expect(doc.getString(hole, 'result'), 'cut'); // it shows while it is dragged
      await g.up();
      await settle();
      expect(doc.getNumber(hole, 'length'), closeTo(20, 3));
      expect(find.byKey(const Key('featureHandleValue')), findsOneWidget);
    } else {
      editor.change(() {
        doc
          ..setNumber(hole, 'length', 20)
          ..setBool(hole, 'reverse', true)
          ..setString(hole, 'result', 'cut');
      });
    }
    expect(doc.getBool(hole, 'reverse'), isTrue);
    await waitFor(() => !doc.partBusy, 'the hole');
    expect(doc.partState.step(hole)!.status, StepStatus.built);
    await tester.tap(find.byKey(const Key('featureDone')));
    await waitFor(() => !editor.active, 'the end of the extrude');
    await waitFor(() => !doc.partBusy, 'the part');
    expect(doc.getBool(sketch, 'visible'), isFalse);
    expect(doc.undoLabel, 'Add Extrude');

    // --- the front edge of the top, rounded
    final front = (['$extrude/$outline:s0', '$extrude/end']..sort()).join('&'); // at y = 0
    if (hasViewport) {
      vp().fitAll();
      await settle(10);
      await tester.tapAt(await shows((x: 60, y: 0, z: 40), front), kind: PointerDeviceKind.mouse);
      await settle();
      await tester.tap(find.byKey(const Key('offer-fillet')));
    } else {
      editor.start(featureOffers(doc, [box], [ShapeRef(kind: 'edge', of: box, name: front)]).first, 'Add Fillet');
    }
    await waitFor(() => editor.active && !doc.partBusy, 'the fillet');
    final fillet = editor.step;
    expect(doc.entityType(fillet), 'fillet');
    expect(doc.partState.step(fillet)!.status, StepStatus.built);
    await tester.tap(find.byKey(const Key('featureDone')));
    await waitFor(() => !editor.active, 'the end of the fillet');
    s.undo();
    await waitFor(() => !doc.partBusy, 'the part');
    expect(doc.exists(fillet), isFalse);
    expect(tester.takeException(), isNull);
    debugPrint('part_flow: done');
  });

  testWidgets('acceptance test 2: an enclosure, its walls changed, saved and exported', (tester) async {
    final f = await Flow.start(tester);
    final Flow(:settle, :waitFor, :built, :tap, :field, :featureDone) = f;
    var doc = f.doc;

    /// Its volume with walls of `t` mm, worked out by hand.
    double expected(double t) {
      const pi = math.pi, k = 4 - pi;
      final q = math.max(0, 6 - t);
      final block = (120 * 80 - k * 36) * 40;
      final inside = ((120 - 2 * t) * (80 - 2 * t) - k * q * q) * (40 - t);
      return block - inside + 4 * pi * 16 * 10 - pi * 225 * t;
    }

    Future<double> volume(int body) async =>
        (await tester.runAsync(() => doc.measure([PartController.bodyRef(body)]).result))!.volume!;
    void allBuilt() {
      for (final step in doc.steps) {
        expect(doc.partState.step(step)!.status, StepStatus.built, reason: doc.partState.step(step)!.message);
      }
    }

    // --- the variable, and a block
    await f.showPanel('variablesTab');
    await tap('addVariable');
    await tester.enterText(find.byKey(const Key('variableName')), 'wall');
    await tester.enterText(find.byKey(const Key('variableExpression')), '2 mm');
    await tap('variableOk');
    await f.hidePanel();
    final wall = doc.list('variable').single;
    await tap('addBox');
    await waitFor(() => f.s.bodies.isNotEmpty && !doc.partBusy, 'the box');
    final box = f.s.bodies.single;
    final [base, block] = doc.steps;
    final outline = doc.listIn('polyline', base).single;
    await settle(10);

    // --- its four corners rounded: one is behind the block
    ShapeRef corner(int a, int b) => ShapeRef(
      kind: 'edge',
      of: box,
      name: (['$block/$outline:s$a', '$block/$outline:s$b']..sort()).join('&'),
    );
    final corners = {
      corner(3, 0): (x: 0.0, y: 0.0, z: 20.0),
      corner(0, 1): (x: 120.0, y: 0.0, z: 20.0),
      corner(1, 2): (x: 120.0, y: 80.0, z: 20.0),
      corner(2, 3): (x: 0.0, y: 80.0, z: 20.0),
    };
    f.part.clear();
    f.s.selected = null;
    await settle();
    for (final MapEntry(key: ref, value: at) in corners.entries) {
      await f.pick(ref, at, add: true);
    }
    expect(f.part.shapes, hasLength(4));
    final round = await f.offer('fillet');
    await field(round, 'radius', '6');
    await featureDone();

    // --- hollow, open at the top, its walls the variable
    await f.pick(ShapeRef(kind: 'face', of: box, name: '$block/end'), (x: 60, y: 40, z: 40));
    final shell = await f.offer('shell');
    await field(shell, 'thickness', 'wall');
    expect(doc.getExpression(shell, 'thickness'), 'wall');
    await featureDone();

    // --- four bosses on its floor
    await f.pick(ShapeRef(kind: 'face', of: box, name: '$shell<$block/start>'), (x: 60, y: 40, z: 2));
    await tap('newSketch');
    await waitFor(() => f.s.sketch != 0, 'the sketch');
    await built();
    DraftViewport drawing() => tester.widget<DraftViewport>(find.byType(DraftViewport));
    for (final at in ['12,12', '108,12', '108,68', '12,68']) {
      drawing().draft
        ..submit('circle')
        ..submit(at)
        ..submit('4')
        ..escape();
    }
    await settle();
    expect(f.s.here('circle'), hasLength(4));
    await tap('finishSketch');
    final bosses = await f.offer('extrude');
    expect(doc.getString(bosses, 'result'), 'add');
    await field(bosses, 'length', '10');
    await featureDone();

    // --- the hole for a fan, from a sketch on the ground plane
    f.part.clear();
    f.s.selected = null;
    await settle();
    await tap('newSketch');
    await tap('plane-xy');
    await tap('sketchStart');
    drawing().draft
      ..submit('circle')
      ..submit('60,40')
      ..submit('15')
      ..escape();
    await settle();
    await tap('finishSketch');
    final fan = await f.offer('extrude');
    await f.choose('result', 'cut');
    await f.choose('extent', 'through');
    await featureDone();
    expect(doc.steps, hasLength(8));
    allBuilt();
    expect(await volume(box), closeTo(expected(2), 1e-3));

    // --- 3 mm walls: everything follows
    await f.showPanel('variablesTab');
    await tap('variable-$wall');
    await tester.enterText(find.byKey(const Key('variableExpression')), '3 mm');
    await tap('variableOk');
    await f.hidePanel();
    await built();
    allBuilt();
    expect(await volume(box), closeTo(expected(3), 1e-3));
    final three = await volume(box);

    // --- a rounding that can't be: the bar says why, and so does the view when it is kept
    Future<void> step(int id, String action) async {
      await f.showPanel('objectsTab');
      final menu = find.byKey(Key('step-menu-$id'));
      final list = find.descendant(of: find.byKey(const Key('objectsPanel')), matching: find.byType(Scrollable));
      await tester.scrollUntilVisible(menu, 80, scrollable: list.first); // only what shows is there
      await settle(2);
      await tap('step-menu-$id');
      await tap('step-$action');
      if (find.byType(BottomSheet).evaluate().isNotEmpty) await f.hidePanel();
      await built();
      await settle();
    }

    await step(round, 'edit');
    await field(round, 'radius', '70');
    expect(doc.partState.step(round)!.status, StepStatus.failed);
    expect(find.byKey(const Key('featureMessage')), findsOneWidget);
    expect(doc.partState.step(round)!.message, contains('70 mm'));
    await featureDone();
    expect(find.byKey(const Key('partProblem')), findsOneWidget);
    await tap('undo');
    await built();
    await settle();
    expect(find.byKey(const Key('partProblem')), findsNothing);
    allBuilt();

    // --- rolled back to before the shell, and forward
    await step(shell, 'rollTo');
    expect(doc.rollback, shell);
    expect(await volume(box), closeTo((120 * 80 - (4 - math.pi) * 36) * 40, 1e-3));
    await tap('rolledBack');
    await built();
    expect(doc.rollback, 0);
    allBuilt();
    expect(await volume(box), closeTo(three, 1e-6));

    if (f.hasViewport) {
      f.part.clear();
      f.s.selected = null;
      f.vp.fitAll();
      await settle(10);
      if (screenshots) {
        final marker = File(p.join(f.root.path, 'aiocad_shot'))..writeAsStringSync('part', flush: true);
        for (var i = 0; i < 200 && marker.existsSync(); i++) {
          await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
          await tester.pump();
        }
        if (marker.existsSync()) marker.deleteSync();
      }
    }

    // --- exported
    await tap('menu');
    await tap('menu-export');
    await tap('menu-export-stl');
    await tap('stlExport');
    await waitFor(() => f.dialogs.exported.keys.any((n) => n.endsWith('.stl')), 'the STL');
    await settle(10);
    await tap('menu');
    await tap('menu-export');
    await tap('menu-export-step');
    await waitFor(() => f.dialogs.exported.keys.any((n) => n.endsWith('.step')), 'the STEP');
    final stl = f.dialogs.exported.entries.firstWhere((e) => e.key.endsWith('.stl')).value;
    final step1 = f.dialogs.exported.entries.firstWhere((e) => e.key.endsWith('.step')).value;
    checkClosed(stl, three);
    checkCorners(String.fromCharCodes(step1));

    // --- saved, closed and opened again
    final path = p.join(f.root.path, 'enclosure.aiocad');
    await tester.runAsync(() => f.app.workspace.save(f.s, 'Saving', path: path));
    await settle();
    final file = File(path);
    expect(f.s.document.isDirty, isFalse);
    if (savePartTo.isNotEmpty) {
      Directory(savePartTo).createSync(recursive: true);
      file.copySync(p.join(savePartTo, 'enclosure.aiocad'));
      File(p.join(savePartTo, 'enclosure.stl')).writeAsBytesSync(stl);
      File(p.join(savePartTo, 'enclosure.step')).writeAsBytesSync(step1);
      File(p.join(savePartTo, 'volume.txt')).writeAsStringSync('${expected(3)}\n');
    }
    final again = (await tester.runAsync(() => AiocadDocument.load(AiocadCore.instance!, file.path).result))!;
    addTearDown(again.dispose);
    doc = again;
    await waitFor(() => !doc.partBusy && doc.partState.bodies.isNotEmpty, 'the part from the file');
    allBuilt();
    expect(doc.steps.last, fan);
    expect(await volume(box), closeTo(three, 1e-9));
    expect(tester.takeException(), isNull);
    debugPrint('part_flow: enclosure done');
  });
}

/// A STEP file of the enclosure, whose corners are where every other device has them: [enclosureCorners].
void checkCorners(String step) {
  expect(step, startsWith('ISO-10303-21;'));
  final text = step.replaceAll(RegExp(r'[\r\n]'), '');
  final points = {
    for (final m in RegExp(r"#(\d+)\s*=\s*CARTESIAN_POINT\('[^']*',\(([^,)]*),([^,)]*),([^,)]*)\)\)").allMatches(text))
      m[1]!: [for (var i = 2; i < 5; i++) double.parse(m[i]!.trim())],
  };
  final corners = [for (final m in RegExp(r"VERTEX_POINT\('[^']*',#(\d+)\)").allMatches(text)) points[m[1]]!];
  expect(corners, hasLength(enclosureCorners.length));
  for (final (x, y, z) in enclosureCorners) {
    final nearest = [
      for (final c in corners) [(c[0] - x).abs(), (c[1] - y).abs(), (c[2] - z).abs()].reduce(math.max),
    ].reduce(math.min);
    expect(nearest, lessThan(1e-7), reason: 'no corner at $x, $y, $z');
  }
}

/// A binary STL whose triangles close up, with about this volume.
void checkClosed(Uint8List bytes, double volume) {
  final data = ByteData.sublistView(bytes);
  final n = data.getUint32(80, Endian.little);
  expect(bytes.length, 84 + n * 50);
  final ids = <(double, double, double), int>{};
  final edges = <(int, int), int>{};
  var sum = 0.0;
  for (var i = 0; i < n; i++) {
    final v = [
      for (var k = 0; k < 3; k++)
        (
          data.getFloat32(96 + i * 50 + k * 12, Endian.little),
          data.getFloat32(100 + i * 50 + k * 12, Endian.little),
          data.getFloat32(104 + i * 50 + k * 12, Endian.little),
        ),
    ];
    final [a, b, c] = v;
    sum += (a.$1 * (b.$2 * c.$3 - b.$3 * c.$2) + a.$2 * (b.$3 * c.$1 - b.$1 * c.$3) + a.$3 * (b.$1 * c.$2 - b.$2 * c.$1)) / 6;
    final id = [for (final q in v) ids.putIfAbsent(q, () => ids.length)];
    for (var k = 0; k < 3; k++) {
      edges.update((id[k], id[(k + 1) % 3]), (x) => x + 1, ifAbsent: () => 1);
    }
  }
  for (final MapEntry(key: (a, b), value: count) in edges.entries) {
    expect((count, edges[(b, a)]), (1, 1), reason: 'the STL has a gap');
  }
  expect(sum, closeTo(volume, volume * 0.005));
}
