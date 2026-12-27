// SPDX-License-Identifier: GPL-3.0-or-later
// Document model and jobs through dart:ffi. Needs a built core:
//   AIOCAD_CORE_LIB=$PWD/../../../build/core/libaiocad_core.so flutter test test/document_ffi_test.dart
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:aiocad_viewport/src/aiocad_core_bindings.g.dart' show AC_ERR_CONFLICT, AC_ERR_REDUNDANT;

void main() {
  final libPath = Platform.environment['AIOCAD_CORE_LIB'];
  final skip = libPath == null ? 'AIOCAD_CORE_LIB not set' : false;

  group('document via FFI', () {
    late AiocadCore core;
    late Directory tmp;
    setUpAll(() {
      core = AiocadCore.openAt(libPath!);
      tmp = Directory.systemTemp.createTempSync('aiocad_doc_test');
    });
    tearDownAll(() => tmp.deleteSync(recursive: true));

    test('edit, read back, undo and redo', () {
      final doc = AiocadDocument.create(core);
      expect(doc.list('layer'), [AC_ENTITY_DEFAULT_LAYER]);
      expect(doc.isDirty, isFalse);
      final box = doc.edit('Add column', () {
        final id = doc.createEntity('column');
        doc.setNumber(id, 'width', 55.5);
        doc.setValue(id, 'colour', const RgbaColour(0x336699FF));
        return id;
      });
      expect(doc.entityType(box), 'column');
      expect(doc.getNumber(box, 'width'), 55.5);
      expect(doc.getValue(box, 'colour'), const RgbaColour(0x336699FF));
      expect(doc.getValue(box, 'layer'), const EntityRef(AC_ENTITY_DEFAULT_LAYER));
      expect(doc.kindOf(box, 'height'), ValueKind.number);
      expect(doc.isDirty, isTrue);
      expect(doc.undoLabel, 'Add column');
      doc.undo();
      expect(doc.exists(box), isFalse);
      expect(doc.redoLabel, 'Add column');
      doc.redo();
      expect(doc.getNumber(box, 'width'), 55.5);
      doc.dispose();
      expect(doc.isDisposed, isTrue);
      expect(() => doc.revision, throwsStateError);
    });

    test('invalid commits throw and change nothing; edit() aborts on error', () {
      final doc = AiocadDocument.create(core);
      final rev = doc.revision;
      expect(
        () => doc.edit('bad', () {
          final id = doc.createEntity('column');
          doc.setNumber(id, 'width', -1);
        }),
        throwsA(isA<AiocadCoreException>().having((e) => e.status, 'status', AC_ERR_INVALID_ARGUMENT)),
      );
      expect(doc.revision, rev);
      expect(doc.list('column'), isEmpty);
      expect(() => doc.edit('boom', () => throw StateError('x')), throwsStateError);
      expect(doc.list('column'), isEmpty);
      doc.begin('still usable');
      doc.renameEntity(AC_ENTITY_DEFAULT_LAYER, 'Walls');
      doc.commit();
      expect(doc.entityName(AC_ENTITY_DEFAULT_LAYER), 'Walls');
      expect(() => doc.getNumber(999, 'width'), throwsA(isA<AiocadCoreException>()));
      doc.dispose();
    });

    test('change stream and changedSince', () async {
      final doc = AiocadDocument.create(core);
      final revisions = <int>[];
      final sub = doc.changes.listen(revisions.add);
      final start = doc.revision;
      final box = doc.edit('a', () => doc.createEntity('column'));
      doc.edit('b', () => doc.setNumber(box, 'depth', 5));
      doc.undo();
      await Future<void>.delayed(const Duration(milliseconds: 100));
      expect(revisions, [start + 1, start + 2, start + 3]);
      expect(doc.changedSince(start), [box]);
      await sub.cancel();
      doc.edit('c', () => doc.setNumber(box, 'depth', 1));
      await Future<void>.delayed(const Duration(milliseconds: 50));
      expect(revisions.length, 3);
      doc.dispose();
    });

    test('a box is a part: steps, rebuilding, a failure, deleting', () async {
      final doc = AiocadDocument.create(core);
      final built = doc.builds.asBroadcastStream();
      Future<PartState> after(void Function() edit) async {
        final revision = doc.revision;
        edit();
        while (doc.partState.revision <= revision) {
          await built.first.timeout(const Duration(seconds: 20));
        }
        return doc.partState;
      }

      late int body;
      var state = await after(() => body = doc.addBox(width: 60, depth: 40, height: 20, name: 'Case'));
      expect(doc.undoLabel, 'Add box');
      expect(doc.entityName(body), 'Case');
      expect(state.bodies, {body});
      final [sketch, extrude] = doc.steps;
      expect([for (final s in state.steps) (s.id, s.type, s.status)],
          [(sketch, 'sketch', StepStatus.built), (extrude, 'extrude', StepStatus.built)]);
      expect(state.step(extrude)!.body, body);

      // An edge that isn't there: the step fails and says so, the body stays.
      late int fillet;
      state = await after(() => fillet = doc.edit('Fillet', () {
            final f = doc.createEntity('fillet');
            doc.setRef(f, 'body', EntityRef(body));
            doc.setShapes(f, 'edges', [ShapeRef(kind: 'edge', of: body, name: '$extrude/nowhere')]);
            return f;
          }));
      expect(state.step(fillet)!.status, StepStatus.failed);
      expect(state.step(fillet)!.message, isNotEmpty);
      expect(state.step(fillet)!.property, 'edges');
      expect(state.step(fillet)!.bad, [0]);
      expect(state.bodies, {body});

      state = await after(() => doc.rollTo(fillet));
      expect(state.step(fillet)!.status, StepStatus.waiting);
      expect(doc.rollback, fillet);
      expect(doc.stepsWith(sketch), [sketch, extrude, fillet]);
      expect(() => doc.moveStep(sketch), throwsA(isA<AiocadCoreException>()));

      state = await after(() => doc.removeBody(body));
      expect(doc.steps, isEmpty);
      expect(doc.list('polyline'), isEmpty);
      expect(state.bodies, isEmpty);
      state = await after(doc.undo);
      expect(state.bodies, {body});
      expect(doc.partBusy, isFalse);
      doc.dispose(); // while still listened to
    });

    test('save and load jobs', () async {
      final path = '${tmp.path}/plan.aiocad';
      final doc = AiocadDocument.create(core);
      final box = doc.edit('Add', () {
        final id = doc.createEntity('column', name: 'Crate ⌂');
        doc.setNumber(id, 'depth', 12.25);
        return id;
      });
      final save = doc.save(path);
      await save.result;
      expect(save.progress, 1.0);
      expect(doc.isDirty, isFalse);
      expect(File(path).existsSync(), isTrue);

      final loaded = await AiocadDocument.load(core, path).result;
      expect(loaded.entityName(box), 'Crate ⌂');
      expect(loaded.getNumber(box, 'depth'), 12.25);
      expect(loaded.isDirty, isFalse);
      loaded.dispose();

      doc.edit('Edit', () => doc.setNumber(box, 'depth', 3));
      final ser = await doc.serialize().result;
      expect(doc.isDirty, isTrue);
      doc.markSaved(ser.saveToken);
      expect(doc.isDirty, isFalse);
      final fromBytes = await AiocadDocument.loadBytes(core, ser.bytes).result;
      expect(fromBytes.getNumber(box, 'depth'), 3);
      fromBytes.dispose();
      doc.dispose();
    });

    test('floors: added, copied, moved, with their own rooms', () {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      expect(doc.floors.single.id, 0);
      expect(doc.floors.single.name, 'Ground floor');
      doc.edit('walls', () {
        const c = [Point2(0, 0), Point2(5000, 0), Point2(5000, 4000), Point2(0, 4000)];
        for (var i = 0; i < 4; ++i) {
          final w = doc.createEntity('wall');
          doc.setPoint(w, 'start', c[i]);
          doc.setPoint(w, 'end', c[(i + 1) % 4]);
        }
        doc.setPoint(doc.createEntity('room', name: 'Hall'), 'label', const Point2(2500, 2000));
      });
      final first = doc.edit('copy', () => doc.copyFloor(0, 'First', rooms: true));
      expect(doc.listIn('wall', first), hasLength(4));
      expect(doc.planInfo(floor: first).rows.single.name, 'Hall');
      final cellar = doc.edit('add', () => doc.addFloor('Cellar', above: false));
      expect([for (final f in doc.floors) (f.id, f.order, f.floor)], [(cellar, -1, -3150), (0, 0, 0), (first, 1, 3150)]);
      doc.edit('move', () => doc.moveFloor(cellar, 2));
      expect([for (final f in doc.floors) f.id], [0, first, cellar]);
      expect(doc.planInfo(floor: cellar).rows, isEmpty);
      expect(() => doc.planInfo(floor: 9999), throwsA(isA<AiocadCoreException>()));
    });

    test('job errors are exceptions with the engine message', () async {
      await expectLater(
        AiocadDocument.load(core, '${tmp.path}/missing.aiocad').result,
        throwsA(isA<AiocadCoreException>()
            .having((e) => e.status, 'status', AC_ERR_IO)
            .having((e) => e.message, 'message', contains("Can't open"))),
      );
      await expectLater(
        AiocadDocument.loadBytes(core, Uint8List.fromList([1, 2, 3])).result,
        throwsA(isA<AiocadCoreException>().having((e) => e.status, 'status', AC_ERR_FORMAT)),
      );
      final job = AiocadDocument.loadBytes(core, Uint8List(0));
      job.cancel();
      await expectLater(
        job.result,
        throwsA(isA<AiocadCoreException>()
            .having((e) => e.status, 'status', anyOf(AC_ERR_CANCELLED, AC_ERR_FORMAT))),
      );
      expect(core.fileSchemaVersion, 9);
    });

    test('drawing values, variables and expressions', () {
      final doc = AiocadDocument.create(core);
      late int pl, c, sp;
      doc.edit('Draw', () {
        final v = doc.createEntity('variable', name: 'wall_t');
        doc.setString(v, 'expression', '9"');
        pl = doc.createEntity('polyline');
        doc.setPoints(pl, 'vertices', const [PointW(0, 0), PointW(10, 0, 1), PointW(10, 10)]);
        doc.setValue(pl, 'closed', true);
        c = doc.createEntity('circle');
        doc.setValue(c, 'centre', const Point2(1, 2));
        doc.setExpression(c, 'radius', 'wall_t / 2');
        sp = doc.createEntity('spline');
        doc.setNumbers(sp, 'knots', [0, 0, 0, 0, 3, 3, 3, 3]);
      });
      expect(doc.getValue(pl, 'vertices'), const [PointW(0, 0), PointW(10, 0, 1), PointW(10, 10)]);
      expect(doc.kindOf(pl, 'vertices'), ValueKind.points);
      expect(doc.getPoint(c, 'centre'), const Point2(1, 2));
      expect(doc.getNumber(c, 'radius'), closeTo(114.3, 1e-9));
      expect(doc.getExpression(c, 'radius'), 'wall_t / 2');
      expect(doc.getNumbers(sp, 'knots').last, 3);
      expect(() => doc.edit('bad', () => doc.setExpression(c, 'radius', '1 +')), throwsA(isA<AiocadCoreException>()));

      final r = core.evaluate('2*wall_t + 1', document: doc, expect: ExprExpect.length);
      expect(r.value, closeTo(457.2 + 1, 1e-9)); // bare 1 = 1 mm in a mm document
      expect(r.lengthDim, 1);
      expect(core.evaluate("4' 6-1/2\"").value, closeTo(1384.3, 1e-9));
      expect(
        () => core.evaluate('2 * walls', document: doc),
        throwsA(isA<ExpressionError>().having((e) => e.position, 'position', 4)),
      );
      expect(core.isValidVariableName('wall_t'), isTrue);
      expect(core.isValidVariableName('mm'), isFalse);
      doc.dispose();
    });

    test('constraints solve, refuse and name what is in the way', () async {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      late int line, dim;
      int rule(String kind, List<Anchor> anchors) {
        final id = doc.createEntity('constraint');
        doc.setString(id, 'kind', kind);
        doc.setAnchors(id, 'anchors', anchors);
        return id;
      }

      int drive(double length) {
        final id = doc.createEntity('dimension');
        doc.setAnchors(id, 'anchors', [Anchor(line)]);
        doc.setBool(id, 'driving', true);
        doc.setNumber(id, 'length', length);
        return id;
      }

      doc.edit('Draw', () {
        line = doc.createEntity('line');
        rule('fixed', [Anchor(line, 'start')]);
        rule('horizontal', [Anchor(line)]);
        dim = drive(100);
      });
      doc.edit('Longer', () => doc.setNumber(dim, 'length', 150));
      expect(doc.getPoint(line, 'end').x, closeTo(150, 1e-9));

      Matcher refused(int status) =>
          throwsA(isA<AiocadCoreException>().having((e) => e.status, 'status', status));
      expect(() => doc.edit('Conflict', () => drive(80)), refused(AC_ERR_CONFLICT));
      expect(doc.conflicts, contains(dim));
      expect(() => doc.edit('Same', () => drive(150), strict: true), refused(AC_ERR_REDUNDANT));
      expect(doc.conflicts, [dim]);

      // As a job: the document can be read meanwhile and is changed when it finishes.
      doc.begin('Job');
      doc.setNumber(dim, 'length', 175);
      final job = doc.commitJob();
      expect(doc.exists(line), isTrue);
      await job.result;
      expect(doc.getPoint(line, 'end').x, closeTo(175, 1e-9));
      expect(doc.conflicts, isEmpty);
      doc.undo();
      expect(doc.getPoint(line, 'end').x, closeTo(150, 1e-9));
    });

    test('constraints that fit, nearest parts and the state', () async {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      late int a, b;
      doc.edit('Draw', () {
        a = doc.createEntity('line');
        doc.setPoint(a, 'end', const Point2(100, 0));
        b = doc.createEntity('line');
        doc.setPoint(b, 'start', const Point2(101, 1));
        doc.setPoint(b, 'end', const Point2(100, 60));
      });
      expect(doc.nearestPart(a, const Point2(90, 5)), Anchor(a, 'end'));
      expect(doc.nearestPart(a, const Point2(90, 5), curve: true), Anchor(a));
      expect(doc.suggestRules(const []), isEmpty);
      final fits = doc.suggestRules([a, b]);
      expect(fits.map((s) => s.kind), containsAllInOrder(['coincident', 'parallel', 'perpendicular']));
      expect(fits.first.each, [
        [Anchor(a, 'end'), Anchor(b, 'start')],
      ]);
      expect((await doc.ruleState().result).groups, 0);
      final rules = <int>[];
      doc.edit('Constrain', () {
        for (final kind in ['coincident', 'perpendicular']) {
          final s = fits.firstWhere((s) => s.kind == kind);
          rules.add(doc.createEntity('constraint'));
          doc.setString(rules.last, 'kind', kind);
          doc.setAnchors(rules.last, 'anchors', s.each.single);
        }
      });
      final state = await doc.ruleState().result;
      expect(state.revision, doc.revision);
      expect(state.dof, 5); // eight values, less two and one
      expect(state.free, {a, b});
      expect(state.full, isEmpty);
      expect(state.glyphs.map((g) => g.rule).toSet(), rules.toSet());
      expect(state.glyphs.first.at.x, closeTo(doc.getPoint(a, 'end').x, 1e-9));
    });

    test('dragging constrained geometry', () async {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      late int c, l;
      doc.edit('Draw', () {
        c = doc.createEntity('circle');
        doc.setNumber(c, 'radius', 10);
        l = doc.createEntity('line');
        doc.setPoint(l, 'start', const Point2(-50, 10));
        doc.setPoint(l, 'end', const Point2(50, 10));
      });
      expect(doc.isConstrained(c), isFalse);
      doc.edit('Tangent', () {
        final r = doc.createEntity('constraint');
        doc.setString(r, 'kind', 'tangent');
        doc.setAnchors(r, 'anchors', [Anchor(l), Anchor(c)]);
      });
      expect(doc.isConstrained(c), isTrue);
      expect(doc.anchorPoint(Anchor(l, 'mid')), const Point2(0, 10));

      var solved = 0;
      final drag = RuleDrag(doc, c, 'radius', tolerance: 0.1, onSolved: () => solved++);
      await drag.settled; // nothing asked yet
      for (var i = 1; i <= 50; i++) {
        drag.move(Point2(0, 10.0 + i));
      }
      await drag.settled;
      expect(solved, inInclusiveRange(1, 50));
      expect(drag.error, isNull);
      expect(drag.outline, hasLength(2));
      doc.edit('Drag', drag.apply);
      drag.dispose();
      drag.dispose();
      expect(doc.getNumber(c, 'radius'), closeTo(60, 1e-6));

      final bad = RuleDrag(doc, l, 'radius', tolerance: 0.1);
      bad.move(const Point2(1, 1));
      await bad.settled;
      expect(bad.error?.status, AC_ERR_INVALID_ARGUMENT);
      bad.dispose();
      await bad.settled;
    });

    test('copy and paste', () {
      final from = AiocadDocument.create(core), to = AiocadDocument.create(core);
      addTearDown(from.dispose);
      addTearDown(to.dispose);
      late int c, sheet;
      from.edit('Draw', () {
        c = from.createEntity('circle');
        from.setPoint(c, 'centre', const Point2(10, 0));
        sheet = from.createEntity('sheet');
      });
      final copied = from.copy([sheet, c]);
      addTearDown(copied.clip.dispose);
      expect(copied.objects, [c]);
      expect(copied.left, 1);
      final pasted = to.paste(copied.clip, by: const Point2(5, 5));
      expect(pasted.left, 0);
      expect(to.getPoint(pasted.objects.single, 'centre'), const Point2(15, 5));
      expect(to.undoLabel, 'Paste');
      expect(() => from.copy([sheet]), throwsA(isA<AiocadCoreException>()));
    });

    test('explode and vertices, with constraints', () {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      late int p;
      doc.edit('Draw', () {
        p = doc.createEntity('polyline');
        doc.setPoints(p, 'vertices', const [PointW(0, 0), PointW(50, 0), PointW(50, 30), PointW(0, 30)]);
        doc.setBool(p, 'closed', true);
        for (final (kind, part) in [('horizontal', 's0'), ('vertical', 's1')]) {
          final c = doc.createEntity('constraint');
          doc.setString(c, 'kind', kind);
          doc.setAnchors(c, 'anchors', [Anchor(p, part)]);
        }
      });
      expect(doc.insertVertex(p, const Point2(20, -1)), 1);
      expect(doc.getAnchors(doc.list('constraint')[1], 'anchors'), [Anchor(p, 's2')]);
      doc.removeVertex(p, 2);
      expect(doc.lostRules, 1); // the vertical side went
      final pieces = doc.explode([p]);
      expect(pieces, hasLength(4));
      expect(doc.exists(p), isFalse);
      expect(doc.lostRules, 0);
      expect(doc.list('constraint'), hasLength(5)); // horizontal and four corners
      expect(() => doc.explode([doc.list('layer').first]), throwsA(isA<AiocadCoreException>()));
    });

    test('anchors and constraints', () {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      late int a, b, c;
      doc.edit('constrain', () {
        a = doc.createEntity('line');
        b = doc.createEntity('line');
        doc.setPoint(b, 'end', const Point2(100, 50));
        c = doc.createEntity('constraint');
        doc.setString(c, 'kind', 'coincident');
        doc.setValue(c, 'anchors', [Anchor(a, 'start'), Anchor(b, 'start')]);
      });
      expect(doc.kindOf(c, 'anchors'), ValueKind.anchors);
      expect(doc.getValue(c, 'anchors'), [Anchor(a, 'start'), Anchor(b, 'start')]);
      doc.edit('whole', () {
        doc.setString(c, 'kind', 'parallel');
        doc.setAnchors(c, 'anchors', [Anchor(a), Anchor(b)]);
      });
      expect(doc.getAnchors(c, 'anchors'), [Anchor(a), Anchor(b)]);
      doc.edit('delete', () => doc.removeEntity(b));
      expect(doc.exists(c), isFalse);
      doc.undo();
      expect(doc.exists(c), isTrue);
    });

    test('sketches, features and what they refer to', () {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      late int body, fillet;
      late ShapeRef edge;
      doc.edit('part', () {
        final sketch = doc.createEntity('sketch');
        final circle = doc.createEntity('circle');
        doc.setRef(circle, 'owner', EntityRef(sketch));
        body = doc.createEntity('body');
        final extrude = doc.createEntity('extrude');
        doc
          ..setRef(extrude, 'sketch', EntityRef(sketch))
          ..setRef(extrude, 'body', EntityRef(body));
        edge = ShapeRef(kind: 'edge', of: body, name: '5/4&5/end', around: '', hint: const [1, 0, 0, 10, 5, 0, 0, 1]);
        fillet = doc.createEntity('fillet');
        doc
          ..setRef(fillet, 'body', EntityRef(body))
          ..setValue(fillet, 'edges', [edge]);
      });
      expect(doc.kindOf(fillet, 'edges'), ValueKind.shapes);
      expect(doc.getValue(fillet, 'edges'), [edge]);
      expect(
        () => doc.edit('bad', () => doc.setShapes(fillet, 'edges', [ShapeRef(kind: 'face', of: body, name: 'x')])),
        throwsA(isA<AiocadCoreException>()),
      );
      expect(doc.getShapes(fillet, 'edges'), [edge]);
    });

    test('sheets, views and tables', () {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      late int view, table, body;
      doc.edit('sheet', () {
        final sheet = doc.createEntity('sheet');
        body = doc.createEntity('body');
        view = doc.createEntity('view');
        table = doc.createEntity('table');
        doc
          ..setRef(view, 'owner', EntityRef(sheet))
          ..setValue(view, 'hidden', [body])
          ..setRef(table, 'owner', EntityRef(sheet))
          ..setValue(table, 'cells', ['No.', 'Größe', '1', '"Lid"']);
      });
      expect(doc.kindOf(view, 'hidden'), ValueKind.refs);
      expect(doc.getValue(view, 'hidden'), [body]);
      expect(doc.kindOf(table, 'cells'), ValueKind.strings);
      expect(doc.getValue(table, 'cells'), ['No.', 'Größe', '1', '"Lid"']);
      doc.edit('delete', () => doc.removeEntity(body));
      expect(doc.getRefs(view, 'hidden'), isEmpty);
      expect(() => doc.edit('bad', () => doc.setStrings(table, 'cells', ['one'])), throwsA(isA<AiocadCoreException>()));
    });

    test('2D edits', () {
      final doc = AiocadDocument.create(core);
      late int h, v;
      doc.edit('L', () {
        h = doc.createEntity('line');
        v = doc.createEntity('line');
        doc.setPoint(v, 'end', const Point2(0, 100));
      });
      final arc = doc.fillet(h, const Point2(50, 0), v, const Point2(0, 50), 10);
      expect(doc.entityType(arc), 'arc');
      expect(doc.getPoint(h, 'start').x, closeTo(10, 1e-9));
      final copies = doc.move([h], const Point2(0, 20), copy: true);
      expect(copies, hasLength(1));
      expect(doc.undoLabel, 'Copy');
      final rotated = doc.rotate([copies[0]], math.pi / 2, Point2.zero);
      expect(doc.getPoint(rotated[0], 'end').x, closeTo(-20, 1e-9));
      final m = Affine2.mirror(Point2.zero, const Point2(0, 1));
      expect(m.apply(const Point2(3, 4)).x, closeTo(-3, 1e-12));
      expect(Affine2.rotate(math.pi / 2, const Point2(1, 1)).apply(const Point2(2, 1)).y, closeTo(2, 1e-12));
      final o = doc.offset(h, 30, const Point2(50, 40));
      expect(doc.extend(o, const Point2(15, 30), boundaries: [v]), isTrue);
      expect(doc.getPoint(o, 'start').x, closeTo(0, 1e-9));
      final cutter = doc.move([v], const Point2(50, 0), copy: true).single; // x = 50
      expect(doc.trim(o, const Point2(90, 30), cutters: [cutter]), [o]);
      expect(doc.getPoint(o, 'end').x, closeTo(50, 1e-9));
      expect(doc.trim(rotated[0], const Point2(-20, 50), cutters: [o]), isEmpty); // nothing crosses it
      expect(() => doc.scale([v], 0, Point2.zero), throwsA(isA<AiocadCoreException>()));
      doc.dispose();
    });

    test('dimension text follows the units and precision', () {
      final doc = AiocadDocument.create(core);
      late int d, a;
      doc.edit('dims', () {
        d = doc.createEntity('dimension');
        doc.setPoints(d, 'points', const [PointW(0, 0), PointW(3822.7, 0), PointW(0, 500)]);
        a = doc.createEntity('dimension');
        doc.setString(a, 'kind', 'angular');
        doc.setPoints(a, 'points', const [PointW(0, 0), PointW(10, 0), PointW(0, 10), PointW(5, 5)]);
      });
      expect(doc.dimensionText(d).text, '3822.7');
      expect(doc.dimensionText(d).value, closeTo(3822.7, 1e-9));
      expect(doc.dimensionText(a).text, '90\u00B0');
      doc.edit('units', () {
        doc.setString(AC_ENTITY_DOCUMENT, 'units', 'ft-in');
        doc.setInt(AC_ENTITY_DOCUMENT, 'dim_precision', 1);
      });
      expect(doc.dimensionText(d).text, '12\'-6.5"');
      final line = doc.edit('line', () => doc.createEntity('line'));
      expect(() => doc.dimensionText(line), throwsA(isA<AiocadCoreException>()));
      doc.dispose();
    });

    test('DXF import and export', () async {
      final fixture = File('../../../tests/fixtures/dxf/basic_r12.dxf');
      final imported = await AiocadDocument.importDxf(core, fixture.path).result;
      expect(imported.report.version, 'AC1009');
      expect(imported.report.converted, greaterThan(0));
      final doc = imported.document;
      expect(doc.list('line'), isNotEmpty);
      expect(doc.isDirty, isFalse);

      final out = '${tmp.path}/out.dxf';
      final written = await doc.exportDxf(out, version: 'AC1015').result;
      expect(written.version, 'AC1015');
      expect(written.converted, imported.report.converted);
      final again = await AiocadDocument.importDxfBytes(core, File(out).readAsBytesSync()).result;
      expect(again.document.list('line').length, doc.list('line').length);
      doc.dispose();
      again.document.dispose();

      await expectLater(
        AiocadDocument.importDxfBytes(core, Uint8List.fromList('nonsense'.codeUnits)).result,
        throwsA(isA<AiocadCoreException>().having((e) => e.status, 'status', AC_ERR_FORMAT)),
      );
    });

    test('thumbnails are saved and read back without loading', () async {
      final doc = AiocadDocument.create(core);
      doc.edit('Add line', () => doc.setPoint(doc.createEntity('line'), 'end', const Point2(50, 20)));
      final path = '${tmp.path}/thumb.aiocad';
      await doc.save(path).result;
      final png = await AiocadDocument.readThumbnail(core, path).result;
      expect(png.sublist(1, 4), 'PNG'.codeUnits);
      doc.dispose();
      final empty = AiocadDocument.create(core);
      await empty.save(path).result;
      expect(await AiocadDocument.readThumbnail(core, path).result, isEmpty);
      empty.dispose();
    });

    test('pictures', () async {
      final doc = AiocadDocument.create(core);
      final bytes = File('../../../tests/fixtures/pictures/corners.png').readAsBytesSync();
      final p = doc.addPicture(bytes);
      expect(p.id, hasLength(64));
      expect((p.width, p.height), (48, 32));
      expect(doc.addPicture(bytes).id, p.id);
      expect(doc.pictureSize(p.id), (width: 48, height: 32));
      expect(doc.pictureSize('0' * 64), isNull);
      expect(
        () => doc.addPicture(Uint8List(0)),
        throwsA(isA<AiocadCoreException>()),
      );
      doc.edit('picture', () => doc.setString(doc.createEntity('image'), 'media', p.id));
      final alone = await doc.exportDxf('${tmp.path}/alone.dxf').result;
      expect(alone.leftOut, {'image': 1});
      final both = await doc.exportDxf('${tmp.path}/both.dxf', pictures: true).result;
      expect(both.leftOut, isEmpty);
      final files = tmp.listSync().whereType<File>().where((f) => f.path.contains('picture-'));
      expect(files.single.readAsBytesSync(), bytes);
      doc.dispose();
    });

    test('DXF report JSON', () {
      final r = DxfReport.fromJson(
          '{"version":"AC1027","converted":3,"kept":{"HATCH":2},"left_out":{"IMAGE":1},"notes":["n"]}');
      expect(r.keptCount, 2);
      expect(r.leftOutCount, 1);
      expect(r.notes, ['n']);
      expect(r.hasNotice, isTrue);
      expect(DxfReport.fromJson('{"version":"AC1009","converted":1}').hasNotice, isFalse);
    });
  }, skip: skip);
}
