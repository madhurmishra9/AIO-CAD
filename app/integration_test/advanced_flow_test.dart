// SPDX-License-Identifier: GPL-3.0-or-later
// The M7 flow on every platform: a small gearbox. Its housing has slanted walls, a swept groove for
// a seal, four M5 threads and a row of ribs; its cover comes from a STEP file. The view is cut open
// to look inside, the cover is mated onto the housing, and a sheet shows the two with a parts list
// and a note on the threads. Where the platform has no viewport, faces and edges are picked by name.
//
//   xvfb-run -a flutter test integration_test/advanced_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/advanced_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/advanced_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';
import 'dart:math' as math;

import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/services/file_dialogs.dart';
import 'package:aio_cad/src/part/assembly_ui.dart' show MateBar;
import 'package:aio_cad/src/part/feature_editor.dart';
import 'package:aio_cad/src/part/part_controller.dart';
import 'package:aio_cad/src/sheet/on_view.dart';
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
    await settle();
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

  /// Points a mate at a face of a part, which shows at [p].
  Future<void> aim(ShapeRef ref, Point3 p) async {
    if (hasViewport) {
      await tester.tapAt(await shows(p, ref.name));
    } else {
      tester.widget<MateBar>(find.byType(MateBar)).part.grab!([ShapeHit(ref, ref.of, p, 0)]);
    }
    await settle();
    await built();
  }

  /// The face of a part of the assembly that lies at [p] and looks along [way], by asking them all.
  ShapeRef faceOf(int instance, int step, Point3 p, {bool round = false}) {
    for (var i = 1; i < 30; i++) {
      final ref = ShapeRef(kind: 'face', of: instance, name: '$step/f$i');
      try {
        final info = doc.describeShape(ref);
        final at = info.point;
        final off = (x: at.x - p.x, y: at.y - p.y, z: at.z - p.z);
        final along = off.x * info.direction.x + off.y * info.direction.y + off.z * info.direction.z;
        final across = off.x * off.x + off.y * off.y + off.z * off.z - along * along;
        if (round ? info.type == 'cylinder' && across < 1e-6 : info.type == 'plane' && along.abs() < 1e-6 && across < 1) return ref;
      } on AiocadCoreException {
        break; // it has no more
      }
    }
    fail('no such face at $p');
  }

  Future<PartMeasurement> measure(int body) async =>
      (await tester.runAsync(() => doc.measure([PartController.bodyRef(body)]).result))!;
}

/// The side of the thread at a place, as the housing names it.
String _thread(AiocadDocument doc, int hole, int sketch, int x, int y) {
  final p = doc.listIn('point', sketch).firstWhere((p) => doc.getPoint(p, 'position') == Point2(x.toDouble(), y.toDouble()));
  return '$hole/$p';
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
    await f.choose('fit', 'thread'); // it offers M5
    expect((doc.getString(hole, 'thread'), doc.getNumber(hole, 'diameter')), ('M5', 4.2));
    await f.choose('extent', 'depth');
    await f.field(hole, 'depth', '12');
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

    // --- what the housing is of, and weighs
    s.selected = housing;
    await settle();
    await f.showPanel('propertiesTab');
    await tester.ensureVisible(find.byKey(Key('pick-material-$housing')));
    await settle();
    await tap('pick-material-$housing');
    await tap('material-Aluminium');
    await f.shot('material');
    await f.hidePanel();
    expect(doc.getNumber(housing, 'density'), closeTo(2700, 50));

    // --- put together: the cover on the housing, over its threads
    final cover3 = s.bodies.firstWhere((b) => b != housing), from = doc.steps.last;
    await tap('menu');
    await tap('menu-new-assembly');
    await tester.tap(find.text('Create'));
    await settle();
    expect(s.assembly, isNot(0));
    await tap('addPart');
    for (final b in [housing, cover3]) {
      await tap('addPart-$b');
    }
    await tap('addPartsGo');
    await built();
    final [below, above] = doc.listIn('instance', s.assembly);
    Placement at() => doc.partState.assemblies[s.assembly]!.places[above]!;
    // A point of the cover, where that is now.
    Point3 there(double x, double y, double z) {
      final Placement(at: o, turn: q) = at();
      // p + 2 w (q × p) + 2 q × (q × p)
      final a = (x: q.y * z - q.z * y, y: q.z * x - q.x * z, z: q.x * y - q.y * x);
      final b = (x: q.y * a.z - q.z * a.y, y: q.z * a.x - q.x * a.z, z: q.x * a.y - q.y * a.x);
      return (x: o.x + x + 2 * (q.w * a.x + b.x), y: o.y + y + 2 * (q.w * a.y + b.y), z: o.z + z + 2 * (q.w * a.z + b.z));
    }

    f.vp.fitAll();
    await settle(10);
    await f.shot('assembly');
    if (f.hasViewport) {
      // Held by nothing yet, it goes with the finger.
      final before = at().at;
      final way = await f.shows(there(60, 40, 6), f.faceOf(above, from, there(60, 40, 6)).name);
      final g = await tester.startGesture(way);
      for (var i = 0; i < 8; i++) {
        await g.moveBy(const Offset(0, -6));
        await tester.pump(const Duration(milliseconds: 50));
      }
      await f.built();
      await g.up();
      await f.built();
      expect((at().at.x - before.x).abs() + (at().at.y - before.y).abs() + (at().at.z - before.z).abs(), greaterThan(3));
      expect(doc.undoLabel, 'Move part');
      s.undo();
      await built();
    }
    part.clear();
    await settle();
    // Seen from below too, so the lower face is picked by its place on the far side: from the list.
    Future<int> mate(ShapeRef a, Point3 p, ShapeRef b, Point3 q) async {
      await tap('addMate');
      await f.aim(a, p);
      await f.aim(b, q);
      final id = part.assembly.mate;
      await f.shot('mate-made');
      expect(id, isNot(0), reason: '${part.assembly.problem}');
      await tap('mateDone');
      await built();
      expect(doc.partState.assemblies[s.assembly]!.problems, isEmpty);
      return id;
    }

    final rim = ShapeRef(kind: 'face', of: below, name: top.name);
    await mate(
      rim, (x: 60, y: 3, z: 50), //
      f.faceOf(above, from, there(60, 40, 6)), there(60, 40, 6),
    );
    // Its outer face against the rim turned it over; level, 6 mm up, it is the right way round again.
    final on = doc.list('mate').single;
    await f.showPanel('objectsTab');
    await tap('mate-menu-$on');
    await tap('assembly-edit');
    await tap('mate-level');
    await f.field(on, 'offset', '6');
    await f.shot('mate');
    await tap('mateDone');
    await built();
    expect(at().at.z, closeTo(50, 1e-6));
    for (final (x, y) in [_bolts[0], _bolts[2]]) {
      part.select([
        ShapeRef(kind: 'face', of: below, name: _thread(doc, hole, points, x, y)),
        f.faceOf(above, from, there(x.toDouble(), y.toDouble(), 0), round: true),
      ], [below, above]);
      await settle();
      await tap('offerMate');
      expect(doc.getString(part.assembly.mate, 'kind'), 'axis');
      await tap('mateDone');
      await built();
      expect(doc.partState.assemblies[s.assembly]!.problems, isEmpty);
    }
    expect([at().at.x, at().at.y], everyElement(closeTo(0, 1e-5)));
    expect(doc.partState.assemblies[s.assembly]!.freedom[above], 0);
    f.vp.fitAll();
    await f.showPanel('objectsTab');
    await f.shot('mated');
    await f.hidePanel();

    // --- a sheet of it, its parts list, and what the threads are
    if (f.phone) {
      await tap('menu');
      await tap('menu-new-sheet');
    } else {
      await tap('newSheet');
    }
    final assembly = s.assembly;
    await tap('sheetCreate');
    await waitFor(() => s.sheet != 0 && !doc.partBusy, 'the sheet');
    final views = s.here('view');
    expect([for (final v in views) doc.getRef(v, 'assembly').id], everyElement(assembly));
    final fromAbove = views.firstWhere((v) => doc.getNumbers(v, 'axes')[4] == 1);
    s.edit('Hide', () => doc.setRefs(fromAbove, 'hidden', [above]));
    await built();
    final d = tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;
    final page = doc.sheetsInfo[s.sheet]!;
    d
      ..submit('table')
      ..submit('assembly')
      ..submit('${page.width - 165},${page.height - 15}');
    await settle();
    expect(d.message, isNull);
    final on2 = ViewFrame.of(doc, fromAbove);
    final edge = on2.toSheet(const Point2(115 - 2.1, 75)), text = on2.toSheet(const Point2(95, 100));
    if (f.hasViewport) {
      d
        ..submit('hn')
        ..submit('${edge.x},${edge.y}');
      expect(d.message, isNull);
      d
        ..submit('${text.x},${text.y}')
        ..escape();
    } else {
      // Nothing can be clicked in a view without one.
      s.edit('Hole note', () {
        final id = doc.createEntity('leader');
        doc
          ..setRef(id, 'owner', EntityRef(s.sheet))
          ..setString(id, 'note', 'hole')
          ..setRef(id, 'view', EntityRef(fromAbove))
          ..setPoints(id, 'points', const [PointW(115, 75), PointW(95, 100)])
          ..setShapes(id, 'shapes', [ShapeRef(kind: 'face', of: below, name: _thread(doc, hole, points, 115, 75))]);
      });
    }
    await built();
    final note = s.here('leader').single;
    expect((doc.getString(note, 'note'), doc.getShapes(note, 'shapes').single.of), ('hole', below));
    s.selected = null;
    f.vp.fitAll();
    await f.shot('assembly-sheet');
    expect(tester.takeException(), isNull);
    debugPrint('advanced_flow: done');
  });
}
