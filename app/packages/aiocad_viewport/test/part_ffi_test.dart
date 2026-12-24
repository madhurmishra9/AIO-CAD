// SPDX-License-Identifier: GPL-3.0-or-later
// Solids and sketches on them through dart:ffi. Needs a built core:
//   AIOCAD_CORE_LIB=$PWD/../../../build/core/libaiocad_core.so flutter test test/part_ffi_test.dart
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  final libPath = Platform.environment['AIOCAD_CORE_LIB'];
  final skip = libPath == null ? 'AIOCAD_CORE_LIB not set' : false;

  group('parts via FFI', () {
    late AiocadCore core;
    setUpAll(() => core = AiocadCore.openAt(libPath!));

    Future<void> built(AiocadDocument doc) async {
      final end = DateTime.now().add(const Duration(seconds: 20));
      while (doc.partBusy) {
        expect(DateTime.now().isBefore(end), isTrue, reason: 'the solids took too long');
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
    }

    test('cut open on screen', () async {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      expect(doc.partState.box, isNull);
      final box = doc.edit('Box', () => doc.addBox(width: 50, depth: 30, height: 20));
      await built(doc);
      expect(doc.partState.box!.$2.z, closeTo(20, 1e-5));
      final revision = doc.revision;
      doc.setSection((point: (x: 0, y: 0, z: 5), direction: (x: 0, y: 0, z: 2)));
      await built(doc);
      final cut = ShapeRef(kind: 'face', of: box, name: '0/cut');
      expect(cut.isCut, isTrue);
      expect(doc.describeShape(cut).point.z, closeTo(5, 1e-9));
      expect((await doc.measure([cut]).result).area, closeTo(1500, 1e-6));
      expect((await doc.measure([ShapeRef(kind: 'body', of: box, name: '')]).result).volume, closeTo(30000, 1e-6)); // whole
      expect(doc.partState.sectionProblem, '');
      expect(() => doc.setSection((point: (x: 0, y: 0, z: 5), direction: (x: 0, y: 0, z: 0))), throwsA(isA<AiocadCoreException>()));
      doc.setSection(null);
      await built(doc);
      expect(() => doc.describeShape(cut), throwsA(isA<AiocadCoreException>()));
      expect(doc.revision, revision);
    }, skip: skip);

    test('what a face or an edge is, and edges taken into a sketch', () async {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      final box = doc.edit('Box', () => doc.addBox(width: 50, depth: 30, height: 20));
      final [base, extrude] = doc.steps;
      final outline = doc.listIn('polyline', base).single;
      await built(doc);

      ShapeRef face(String name) => ShapeRef(kind: 'face', of: box, name: '$extrude/$name');
      final top = doc.describeShape(face('end'));
      expect(top.type, 'plane');
      expect(top.point.z, closeTo(20, 1e-9));
      expect(top.direction.z, closeTo(1, 1e-12));
      expect(() => doc.describeShape(face('nothing')), throwsA(isA<AiocadCoreException>()));

      final names = ['$extrude/$outline:s0', '$extrude/end']..sort();
      final edge = ShapeRef(kind: 'edge', of: box, name: names.join('&'));
      expect(doc.describeShape(edge).type, 'line');

      final sketch = doc.edit('Sketch', () {
        final id = doc.createEntity('sketch');
        doc
          ..setString(id, 'plane', 'face')
          ..setShapes(id, 'face', [face('end')]);
        return id;
      });
      await built(doc);
      final made = doc.edit('Project', () => doc.project(sketch, [face('end')]));
      expect(made, hasLength(4)); // the edges around it
      expect(doc.edit('Project', () => doc.project(sketch, [edge])), isEmpty); // it has that
      expect(doc.listIn('line', sketch), hasLength(4));
      expect(doc.listIn('projection', sketch), hasLength(4));
      expect(doc.listIn('line', 0), isEmpty);

      // The state is of one sketch or of the drawing.
      final state = await doc.ruleState(sketch: sketch).result;
      expect(state.glyphs.where((g) => g.kind == 'projected'), hasLength(4));
      expect((await doc.ruleState().result).glyphs, isEmpty);
      expect(state.dof, 0);
    });

    test('the speed of this device', () async {
    final r = await AiocadDocument.measureSpeed(core).result;
    addTearDown(r.document.dispose);
    expect(r.speed.features, 30);
    expect(r.speed.triangles, greaterThan(1000));
    expect(r.speed.build, greaterThan(0));
    expect(r.speed.change, greaterThan(0));
    expect(r.document.list('revolve'), hasLength(1));
  });

  test('export and measure', () async {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      final dir = Directory.systemTemp.createTempSync('aiocad_part_ffi');
      addTearDown(() => dir.deleteSync(recursive: true));
      final path = '${dir.path}/out';
      await expectLater(doc.exportStl(path).result, throwsA(isA<AiocadCoreException>())); // nothing to export
      expect(File(path).existsSync(), isFalse);

      // No waiting for the solid: the export does that.
      final box = doc.edit('Box', () => doc.addBox(width: 50, depth: 30, height: 20));
      final stl = await doc.exportStl(path, fineness: StlFineness.fine).result;
      expect((stl.bodies, stl.triangles, stl.closed), (1, 12, true));
      expect(stl.failed, isEmpty);
      expect(File(path).lengthSync(), 84 + 12 * 50);
      expect(stl.bytes, 84 + 12 * 50);
      final step = await doc.exportStep(path, title: 'Größe', bodies: [box]).result;
      expect(step.bodies, 1);
      expect(File(path).readAsStringSync(), allOf(startsWith('ISO-10303-21;'), contains("'Gr\\X2\\00F6")));

      final body = await doc.measure([ShapeRef(kind: 'body', of: box, name: '')]).result;
      expect(body.volume, closeTo(30000, 1e-6));
      expect(body.size!.y, closeTo(30, 1e-6));
      expect(body.length, isNull);
      final extrude = doc.steps.last;
      final faces = await doc.measure([
        for (final f in ['start', 'end']) ShapeRef(kind: 'face', of: box, name: '$extrude/$f'),
      ]).result;
      expect(faces.distance, closeTo(20, 1e-9));
      expect((faces.to!.z - faces.from!.z).abs(), closeTo(20, 1e-9));
      expect(faces.angle, 0);
      expect(faces.area, closeTo(3000, 1e-6));
      await expectLater(doc.measure([const ShapeRef(kind: 'body', of: 999, name: '')]).result,
          throwsA(isA<AiocadCoreException>()));
    });
  }, skip: skip);
}
