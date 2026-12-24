// SPDX-License-Identifier: GPL-3.0-or-later
// The M7 flow on every platform: a small gearbox. Its housing has slanted walls, a swept groove for
// a seal, four M5 threads and a row of ribs; its cover comes from a STEP file. The view is cut open
// to look inside. Where the platform has no viewport, faces and edges are picked by name.
//
//   xvfb-run -a flutter test integration_test/advanced_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/advanced_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/advanced_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';
import 'dart:math' as math;

import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/services/file_dialogs.dart';
import 'package:aio_cad/src/part/feature_editor.dart';
import 'package:aio_cad/src/part/part_controller.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart' hide Flow;
import 'package:path/path.dart' as p;

import 'part_flow_test.dart' show Flow, screenshots;

/// The bolts, 5 mm from the edges.
const _bolts = [(5, 5), (115, 5), (115, 75), (5, 75)];

extension on Flow {
  Future<void> shot(String name) async {
    if (!screenshots) return;
    await settle(10);
    final marker = File(p.join(root.path, 'aiocad_shot'))..writeAsStringSync(name, flush: true);
    for (var i = 0; i < 200 && marker.existsSync(); i++) {
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
      await tester.pump();
    }
    if (marker.existsSync()) marker.deleteSync();
  }

  /// Draws on a new sketch: on a face, or on a base plane.
  Future<int> sketch(List<String> commands, {ShapeRef? face, String plane = 'xy', String offset = ''}) async {
    s.addSketch('Sketch', face: face, plane: plane, offset: offset);
    await waitFor(() => s.sketch != 0, 'the sketch');
    await built();
    final sketch = s.sketch, draft = tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;
    for (final c in commands) {
      c == '.' ? draft.escape() : draft.submit(c);
      expect(draft.message, isNull, reason: c);
    }
    draft.escape();
    await settle();
    await tap('finishSketch');
    await built();
    return sketch;
  }

  Future<int> make(FeatureOffer offer) async {
    part.editor.start(offer, 'Add ${offer.kind.name}');
    await settle();
    await built();
    return part.editor.step;
  }

  void allBuilt() {
    for (final st in doc.steps) {
      final state = doc.partState.step(st)!;
      expect(state.status, StepStatus.built, reason: '${doc.entityType(st)}: ${state.message}');
    }
  }

  Future<PartMeasurement> measure(int body) async =>
      (await tester.runAsync(() => doc.measure([PartController.bodyRef(body)]).result))!;
}

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a gearbox: housing, imported cover, cut open', (tester) async {
    final f = await Flow.start(tester);
    final Flow(:s, :doc, :part, :tap, :built, :settle, :waitFor) = f;

    // --- the cover comes from another program: a plate of 6 mm with four holes, and one part more
    final cover = File(p.join(f.root.path, 'cover.step'));
    {
      final other = AiocadDocument.create(AiocadCore.instance!);
      addTearDown(other.dispose);
      other.edit('Cover', () {
        final box = other.addBox(width: 120, depth: 80, height: 6);
        final at = other.createEntity('sketch');
        for (final (x, y) in _bolts) {
          final c = other.createEntity('point');
          other
            ..setRef(c, 'owner', EntityRef(at))
            ..setPoint(c, 'position', Point2(x.toDouble(), y.toDouble()));
        }
        final hole = other.createEntity('hole');
        other
          ..setRef(hole, 'sketch', EntityRef(at))
          ..setRef(hole, 'body', EntityRef(box))
          ..setNumber(hole, 'diameter', 5.5)
          ..setBool(hole, 'reverse', true)
          ..renameEntity(box, 'Cover')
          ..renameEntity(other.addBox(width: 10, depth: 10, height: 10), 'Test piece');
      });
      await waitFor(() => !other.partBusy, 'the cover');
      expect(other.partState.steps.map((e) => e.message), everyElement(''));
      await tester.runAsync(() => other.exportStep(cover.path, title: 'cover', bodies: other.list('body')).result);
    }

    // --- the housing: a block, its walls slanted so that its top keeps its size
    await tap('addBox');
    await waitFor(() => s.bodies.isNotEmpty && !doc.partBusy, 'the box');
    final housing = s.bodies.single;
    s.rename('Rename', housing, 'Housing');
    final [base, block] = doc.steps;
    final outline = doc.listIn('polyline', base).single;
    s.setLength('Height', block, 'length', 50);
    await built();
    ShapeRef face(String name) => ShapeRef(kind: 'face', of: housing, name: name);
    part.select([for (var i = 0; i < 4; i++) face('$block/$outline:s$i')], [housing]);
    await settle();
    final draft = await f.offer('draft');
    await f.field(draft, 'angle', '2');
    await f.field(draft, 'offset', '50');
    await f.shot('draft');
    await f.featureDone();

    // --- hollow, with thick walls
    f.vp.fitAll();
    await settle(10);
    final top = face('$block/end');
    await f.pick(top, (x: 60, y: 40, z: 50));
    final shell = await f.offer('shell');
    await f.field(shell, 'thickness', '14');
    await f.featureDone();

    // --- a groove for a seal, swept around the rim
    final path = await f.sketch([
      'polyline', '60,10', '110,10', '110,70', '10,70', '10,10', 'close', //
    ], face: top);
    final round = await f.sketch(['circle', '10,50', '1'], plane: 'yz', offset: '60');
    s.selection = [round, path];
    await settle();
    final groove = await f.offer('sweep');
    if (doc.getString(groove, 'result') != 'cut') await f.choose('result', 'cut');
    await f.shot('sweep');
    await f.featureDone();
    f.allBuilt();

    // --- threads for four M5 bolts
    final points = await f.sketch(['point', for (final (x, y) in _bolts) '$x,$y'], face: top);
    s.selection = [points];
    await settle();
    final hole = await f.offer('hole');
    await f.shot('hole');
    await f.featureDone();
    expect(doc.getRef(hole, 'body').id, housing);

    // --- ribs on its floor, in a row
    final floor = face('$shell<$block/start>');
    final rib = await f.sketch(['rectangle', '30,14', '34,66'], face: floor);
    final ribs = await f.make(FeatureOffer(FeatureKind.extrude, sketch: rib));
    await f.field(ribs, 'length', '8');
    await f.featureDone();
    s.selection = [ribs];
    await settle();
    final row = await f.offer('pattern');
    await f.shot('pattern');
    await f.featureDone();
    expect(doc.entityType(row), 'pattern');
    f.allBuilt();

    // --- the cover
    f.dialogs.nextModel = PickedDocument(name: 'cover.step', path: cover.path);
    await tap('menu');
    await tap('menu-import-model');
    await waitFor(() => find.byKey(const Key('importDialog')).evaluate().isNotEmpty, 'the dialog');
    await f.shot('import');
    await tap('importPart-1'); // not that one
    await tap('importGo');
    expect(s.bodies, hasLength(2));
    await built();
    f.allBuilt();
    expect(
      (await f.measure(s.bodies.firstWhere((b) => b != housing))).volume,
      closeTo((120 * 80 - 4 * math.pi * 2.75 * 2.75) * 6, 0.01),
    );

    // --- cut open
    part.clear();
    s.selected = null;
    f.vp.fitAll();
    await settle(10);
    await tap('sectionView');
    await built();
    expect(find.byKey(const Key('sectionBar')), findsOneWidget);
    if (f.hasViewport) {
      final handle = find.byKey(const Key('sectionHandle'));
      await waitFor(() => handle.evaluate().isNotEmpty, 'the handle');
      final before = part.section.position;
      final camera = f.vp.camera!, h = part.section.handle;
      final pull = camera.project(h.at(before + 20))! - camera.project(h.at(before))!;
      final g = await tester.startGesture(tester.getCenter(handle));
      for (var i = 0; i < 10; i++) {
        await g.moveBy(pull / 10);
        await tester.pump(const Duration(milliseconds: 50));
      }
      await g.up();
      await built();
      expect(part.section.position, closeTo(before + 20, 3));
    }
    await f.shot('section');
    await tap('sectionClose');
    await built();
    expect(tester.takeException(), isNull);
    debugPrint('advanced_flow: done');
  });
}
