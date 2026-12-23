// SPDX-License-Identifier: GPL-3.0-or-later
// The M5 part flow on every platform. So far: a sketch on the top of a box, with an edge of the box
// taken into it, which then follows the box; its circle pulled through the box as a hole; an edge
// rounded. Where the platform has no viewport, faces and edges
// are picked by name, and the log says so.
//
//   xvfb-run -a flutter test integration_test/part_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/part_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/part_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/part/feature_editor.dart';
import 'package:aio_cad/src/part/feature_ui.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';

import '../test/support.dart';

/// --dart-define=AIOCAD_TEST_PHONE=true runs the phone variant on a desktop.
const testPhone = bool.fromEnvironment('AIOCAD_TEST_PHONE');

/// --dart-define=AIOCAD_EXPECT_NO_VIEWPORT=true: the platform has no viewport (KNOWN_GAPS G13, G25).
const expectNoViewport = bool.fromEnvironment('AIOCAD_EXPECT_NO_VIEWPORT');

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a sketch on a box: pick the face, project an edge, finish, change the box', (tester) async {
    expect(AiocadCore.instance, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    final mobile = testPhone || Platform.isAndroid || Platform.isIOS;
    if (testPhone) {
      tester.view.physicalSize = const Size(390, 844) * tester.view.devicePixelRatio;
      addTearDown(tester.view.resetPhysicalSize);
    }
    final root = Directory.systemTemp.createTempSync('aiocad_part_flow');
    addTearDown(() => root.deleteSync(recursive: true));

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

    final services = await testServices(root: root, dialogs: FakeFileDialogs(savesInAppStorage: mobile));
    await tester.pumpWidget(AiocadApp(services: services));
    await settle();
    final app = tester.state<AiocadAppState>(find.byType(AiocadApp));
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle();
    final s = app.workspace.active!;
    final doc = s.document;
    final view = find.byType(AiocadViewport);
    AiocadViewportController vp() => tester.widget<AiocadViewport>(view).controller!;
    await waitFor(() => vp().isReady || vp().error != null, 'the viewport');
    final hasViewport = vp().error == null;
    if (expectNoViewport) expect(hasViewport, isFalse, reason: 'this platform was expected to have no viewport');
    if (!hasViewport) debugPrint('part_flow: no viewport here (${vp().error}); faces are picked by name');

    // --- a box, and its top
    await tester.tap(find.byKey(const Key('addBox')));
    await waitFor(() => s.bodies.isNotEmpty && !doc.partBusy, 'the box');
    final box = s.bodies.single;
    final [base, extrude] = doc.steps;
    final outline = doc.listIn('polyline', base).single;
    final top = ShapeRef(kind: 'face', of: box, name: '$extrude/end');
    final back = (['$extrude/$outline:s2', '$extrude/end']..sort()).join('&'); // at y = 80

    /// Where a point of the part shows, once `what` is what a click there finds.
    Future<Offset> shows(Point3 p, String name) async {
      Offset? at;
      await waitFor(() {
        at = vp().camera?.project(p);
        return at != null && (Offset.zero & tester.getSize(view)).contains(at!) && vp().pick3d(at!, radius: 4).any((h) => h.ref.name == name);
      }, '$name under the cursor');
      return tester.getTopLeft(view) + at!;
    }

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
      final pull = camera.project(h.at(-15))! - camera.project(h.at(10))!;
      // In steps, as a finger does.
      final g = await tester.startGesture(tester.getCenter(handle));
      for (var i = 0; i < 10; i++) {
        await g.moveBy(pull / 10);
        await tester.pump(const Duration(milliseconds: 30));
      }
      expect(doc.getString(hole, 'result'), 'cut'); // it shows while it is dragged
      await g.up();
      await settle();
      expect(doc.getNumber(hole, 'length'), closeTo(15, 3));
      expect(find.byKey(const Key('featureHandleValue')), findsOneWidget);
    } else {
      editor.change(() {
        doc
          ..setNumber(hole, 'length', 15)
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
}
