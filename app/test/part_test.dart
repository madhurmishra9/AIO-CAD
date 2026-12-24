// SPDX-License-Identifier: GPL-3.0-or-later
// Part mode in the shell: sketches (M5). As widget_test.dart, it needs the engine and has no native
// viewport, so nothing can be picked on the screen here (integration_test/ does that).
import 'dart:math' as math;
import 'dart:io';
import 'dart:typed_data';

import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/tools.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aio_cad/src/part/feature_editor.dart';
import 'package:aio_cad/src/part/feature_ui.dart';
import 'package:aio_cad/src/part/measure_ui.dart';
import 'package:aio_cad/src/part/part_controller.dart';
import 'package:aio_cad/src/services/file_dialogs.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'pumps.dart';
import 'support.dart';

void main() {
  final engineSkip = AiocadCore.instance == null;
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_part'));
  tearDown(() => root.deleteSync(recursive: true));

  /// The app with a new, empty document.
  Future<DocumentSession> start(
    WidgetTester tester, {
    Size size = const Size(1280, 800),
    FakeFileDialogs? dialogs,
  }) async {
    tester.view.physicalSize = size;
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final services = await tester.runAsync(() => testServices(root: root, dialogs: dialogs));
    await tester.pumpWidget(AiocadApp(services: services!));
    final app = tester.state<AiocadAppState>(find.byType(AiocadApp));
    app.workspace.presentJob = <T>(job, label) => job.result;
    await tester.runAsync(app.workspace.refreshLists);
    await settle(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    return app.workspace.active!;
  }

  Future<void> tap(WidgetTester tester, String key) async {
    await tester.tap(find.byKey(Key(key)));
    await tabs(tester); // dialogs and sheets move in and out
  }

  DraftController draftOf(WidgetTester tester) => tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;

  testWidgets('a sketch exported as DXF, without its construction lines', (tester) async {
    final dialogs = FakeFileDialogs();
    final s = await start(tester, dialogs: dialogs);
    final doc = s.document;
    late int sketch;
    s.edit('sketch', () {
      sketch = doc.createEntity('sketch', name: 'Bracket');
      for (final guide in [false, true]) {
        final circle = doc.createEntity('circle');
        doc.setRef(circle, 'owner', EntityRef(sketch));
        doc.setBool(circle, 'construction', guide);
      }
      doc.createEntity('line'); // in the drawing, not on the sketch
    });
    await settle(tester);
    await tap(tester, 'objectsTab');
    await tap(tester, 'step-menu-$sketch');
    await tap(tester, 'step-dxf');
    await tap(tester, 'dxf-version-AC1027');
    await settleUntil(tester, () => dialogs.exported.isNotEmpty, 'the export');
    final back = await tester.runAsync(() => AiocadDocument.importDxfBytes(doc.core, dialogs.exported['Bracket.dxf']!).result);
    expect(back!.document.list('circle'), hasLength(1));
    expect(back.document.list('line'), isEmpty);
    back.document.dispose();
    expect(find.textContaining('without construction lines'), findsOneWidget);
  }, skip: engineSkip);

  testWidgets('a sketch on a plane: draw on it, finish, go back, undo', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    expect(find.textContaining('Start a sketch'), findsOneWidget);
    await tap(tester, 'newSketch');
    await tester.tap(find.byKey(const Key('plane-yz')));
    // A length that can't be read is refused where it was typed.
    await tester.enterText(find.byKey(const Key('sketchOffset')), 'nonsense');
    await tap(tester, 'sketchStart');
    expect(doc.list('sketch'), isEmpty);
    expect(tester.widget<TextField>(find.byKey(const Key('sketchOffset'))).decoration!.errorText, isNotNull);
    await tester.enterText(find.byKey(const Key('sketchOffset')), '10+15');
    await tap(tester, 'sketchStart');

    final sketch = doc.list('sketch').single;
    expect(s.sketch, sketch);
    expect(s.mode, WorkMode.part);
    expect(doc.getString(sketch, 'plane'), 'yz');
    expect(doc.getNumber(sketch, 'offset'), 25);
    expect(doc.getExpression(sketch, 'offset'), '10+15');
    expect(find.text('Sketch 1'), findsWidgets);
    expect(find.textContaining('Project takes edges'), findsOneWidget);

    // Draft's tools, without what a sketch can't hold.
    expect(find.byKey(const Key('tool-line')), findsOneWidget);
    expect(find.byKey(const Key('tool-project')), findsOneWidget);
    for (final t in ['text', 'hatch']) {
      expect(find.byKey(Key('tool-$t')), findsNothing);
    }
    final d = draftOf(tester);
    d.submit('hatch');
    expect(d.tool, isNull);
    expect(d.message, contains("can't hold"));

    // What is drawn is on the sketch, and keeps its shape: automatic constraints are on.
    expect(d.auto, isTrue);
    d
      ..submit('rec')
      ..submit('0,0')
      ..submit('60,40')
      ..submit('dcl')
      ..submit('0,0');
    d.escape();
    final outline = doc.list('polyline').single;
    expect(doc.getRef(outline, 'owner').id, sketch);
    await settle(tester);
    expect(s.here('polyline'), [outline]);
    expect(s.here('constraint'), isNotEmpty);
    expect(find.textContaining('Project takes edges'), findsNothing);
    await settleUntil(tester, () => find.byKey(const Key('rulesChip')).evaluate().isNotEmpty, 'the state');

    // Finished, the part shows again with the sketch selected.
    await tap(tester, 'finishSketch');
    expect(s.sketch, 0);
    expect(s.selected, sketch);
    expect(find.byType(DraftViewport), findsNothing);
    expect(find.byKey(const Key('addBox')), findsOneWidget);

    // Draft's drawing has nothing of it.
    s.mode = WorkMode.draft;
    await settle(tester);
    expect(s.here('polyline'), isEmpty);
    expect(find.byKey(const Key('rulesChip')), findsNothing);
    expect(draftOf(tester).auto, isFalse);
    d.submit('project');
    expect(d.message, contains('Part mode'));
    await tester.tap(find.byKey(const Key('objectsTab')));
    await tabs(tester);
    expect(find.byKey(const Key('objects-polyline')), findsNothing);
    s.mode = WorkMode.part;
    s.selected = sketch;
    await settle(tester);

    // Back to it, and undo until it is gone.
    await tap(tester, 'editSketch-$sketch');
    expect(s.sketch, sketch);
    d.start(DraftToolKind.line);
    s.undo();
    await settle(tester);
    expect(doc.exists(outline), isFalse);
    expect(s.sketch, sketch);
    s.undo();
    await settle(tester);
    expect(doc.exists(sketch), isFalse);
    expect(s.sketch, 0);
    expect(d.tool, isNull);
    expect(find.byKey(const Key('newSketch')), findsOneWidget);
  }, skip: engineSkip);

  testWidgets('a sketch on a face takes edges of the part, which it then follows', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    final box = s.addBox('Box'); // 120 x 80 x 40
    final [base, extrude] = doc.steps;
    final outline = doc.listIn('polyline', base).single;
    Future<void> built() => settleUntil(tester, () => !doc.partBusy, 'the solids');
    await built();
    ShapeRef face(String name) => ShapeRef(kind: 'face', of: box, name: '$extrude/$name');
    final top = doc.describeShape(face('end'));
    expect(top.type, 'plane');
    expect(top.direction.z, closeTo(1, 1e-12));
    expect(top.point.z, closeTo(40, 1e-9));

    // The underside, seen from below: its y runs the other way, which the view here shows.
    final sketch = s.addSketch('Sketch', face: face('start'));
    await built();
    expect(s.document.partState.step(sketch)!.status, StepStatus.built);
    final d = draftOf(tester);
    d.start(DraftToolKind.project);
    final tool = d.tool! as ProjectTool;
    expect(d.placesPoints, isFalse);
    // The side of the box that x runs along, away from the origin.
    final edge = ['$extrude/$outline:s2', '$extrude/start']..sort();
    tool.pickShape(ShapeRef(kind: 'edge', of: box, name: edge.join('&')));
    await settle(tester);
    final line = s.here('line').single;
    expect(s.here('projection'), hasLength(1));
    expect(doc.undoLabel, 'Project');
    expect(() => tool.pickShape(ShapeRef(kind: 'edge', of: box, name: edge.join('&'))), throwsStateError);
    double y() => doc.getPoint(line, 'start').y;
    expect(y(), closeTo(-80, 1e-9));
    d.escape();

    // Its link shows as a constraint does.
    final link = s.here('projection').single;
    await settleUntil(tester, () => find.byKey(Key('glyph-$link')).evaluate().isNotEmpty, 'its glyph');
    s.selection = [link];
    await settle(tester);
    expect(find.text('Constraint: Projected'), findsOneWidget);
    expect(find.byKey(const Key('ruleDelete')), findsOneWidget);

    // The box grows, and the line goes with it. One undo step takes both back.
    s.setLength('Depth', boxPart(doc, box, 'depth'), 'length', 95);
    await built();
    await settleUntil(tester, () => (y() + 95).abs() < 1e-6, 'the line to follow');
    s.undo();
    await built();
    await settleUntil(tester, () => (y() + 80).abs() < 1e-6, 'the line to go back');
    await tester.tap(find.byKey(const Key('ruleDelete')));
    await settle(tester);
    expect(s.here('line'), [line]); // an ordinary one now
    expect(s.here('projection'), isEmpty);
  }, skip: engineSkip);

  testWidgets('on a phone: Sketch in the bar, tools in the sheet, Finish above the drawing', (tester) async {
    final s = await start(tester, size: const Size(390, 844));
    await tap(tester, 'newSketch');
    await tap(tester, 'sketchStart');
    expect(s.sketch, isNot(0));
    expect(tester.takeException(), isNull);
    await tap(tester, 'drawSheet');
    expect(find.byKey(const Key('tool-project')), findsOneWidget);
    expect(find.byKey(const Key('tool-text')), findsNothing);
    await tap(tester, 'tool-circle');
    final d = draftOf(tester);
    expect(d.tool!.kind, DraftToolKind.circle);
    d
      ..submit('0,0')
      ..submit('12');
    await settle(tester);
    expect(s.here('circle'), hasLength(1));
    await tap(tester, 'finishSketch');
    expect(find.byKey(const Key('newSketch')), findsOneWidget);
    // Its origin on the properties sheet, and the way back.
    await tap(tester, 'propertiesSheet');
    expect(find.byKey(Key('editSketch-${s.selected}')), findsOneWidget);
  }, skip: engineSkip);

  PartController partOf(WidgetTester tester) => tester.widget<FeatureOffers>(find.byType(FeatureOffers)).part;

  /// A 60 x 40 rectangle on a new sketch, finished: it is selected.
  int plate(DocumentSession s, {ShapeRef? face, double size = 60}) {
    final sketch = s.addSketch('Sketch', face: face);
    s.edit('Outline', () {
      final id = s.document.createEntity('polyline');
      s.document
        ..setRef(id, 'owner', EntityRef(sketch))
        ..setPoints(id, 'vertices', [
          PointW(0, 0),
          PointW(size, 0),
          PointW(size, size * 2 / 3),
          PointW(0, size * 2 / 3),
        ])
        ..setBool(id, 'closed', true);
    });
    s.finishSketch();
    return sketch;
  }

  Future<void> choose(WidgetTester tester, String name, String value) async {
    await tester.tap(
      find.byWidgetPredicate(
        (w) => w.key is ValueKey<(String, String, String)> && (w.key! as ValueKey<(String, String, String)>).value.$2 == name,
      ),
    );
    await tabs(tester);
    await tester.tap(find.byKey(Key('feature-$name-$value')).last);
    await tabs(tester);
  }

  testWidgets('a feature is one undo step, cancel leaves nothing, and Done hides its sketch', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    Future<void> built() => settleUntil(tester, () => !doc.partBusy, 'the solids');
    expect(find.byKey(const Key('offer-extrude')), findsNothing);
    final sketch = plate(s);
    await settle(tester);
    expect(find.byKey(const Key('offer-revolve')), findsOneWidget);
    await tap(tester, 'offer-extrude');
    final step = doc.steps.last;
    expect(doc.entityType(step), 'extrude');
    expect(find.byKey(const Key('featureBar')), findsOneWidget);
    expect(find.byKey(const Key('offer-extrude')), findsNothing);
    await built();
    expect(doc.partState.step(step)!.status, StepStatus.built);

    await tester.enterText(find.byKey(Key('prop-length-$step')), '5*5');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(doc.getNumber(step, 'length'), 25);
    await tap(tester, 'feature-reverse');
    expect(doc.getBool(step, 'reverse'), isTrue);

    // Cancel: as if it had never been.
    await tap(tester, 'featureCancel');
    expect(doc.exists(step), isFalse);
    expect(doc.canRedo, isFalse);
    expect(doc.undoLabel, 'Outline');
    expect(doc.getBool(sketch, 'visible'), isTrue);
    expect(find.byKey(const Key('featureBar')), findsNothing);
    expect(s.selected, sketch);
    await tap(tester, 'offer-extrude');
    final again = doc.steps.last;
    // Text that can't be read keeps the bar open, and what is typed but not entered counts.
    await tester.enterText(find.byKey(Key('prop-length-$again')), 'nonsense');
    await tap(tester, 'featureDone');
    expect(find.byKey(const Key('featureBar')), findsOneWidget);
    await tester.enterText(find.byKey(Key('prop-length-$again')), '30');
    await tap(tester, 'featureDone');
    expect(find.byKey(const Key('featureBar')), findsNothing);
    expect(doc.getNumber(again, 'length'), 30);
    expect(doc.getBool(sketch, 'visible'), isFalse);
    final body = s.bodies.single;
    expect(s.selected, body);
    expect(doc.undoLabel, 'Add Extrude');
    s.undo();
    expect(s.bodies, isEmpty);
    expect(doc.undoLabel, 'Outline');
    s.redo();
    s.selected = body;
    await built();
    await settle(tester);

    // Changing it later, and cancelling that, brings the first size back.
    await tester.ensureVisible(find.byKey(Key('editFeature-$again')));
    await tap(tester, 'editFeature-$again');
    await tester.enterText(find.byKey(Key('prop-length-$again')), '12');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(doc.undoLabel, 'Change Extrude 1');
    await tap(tester, 'featureCancel');
    expect(doc.getNumber(again, 'length'), 30);
    expect(doc.undoLabel, 'Add Extrude');

    // An undo from elsewhere ends the change.
    await tap(tester, 'editFeature-$again');
    s.undo();
    await settle(tester);
    expect(partOf(tester).editor.active, isFalse);
    s.redo();
    s.remove('Delete', again);
    expect(doc.getBool(sketch, 'visible'), isTrue);
  }, skip: engineSkip);

  testWidgets('taps give features their edges, faces and results', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    final box = s.addBox('Box');
    final [_, extrude] = doc.steps;
    Future<void> built() => settleUntil(tester, () => !doc.partBusy, 'the solids');
    await built();
    await settle(tester);
    final part = partOf(tester), editor = part.editor;
    ShapeRef face(String name) => ShapeRef(kind: 'face', of: box, name: '$extrude/$name');
    ShapeRef edge(String a, String b) =>
        ShapeRef(kind: 'edge', of: box, name: (['$extrude/$a', '$extrude/$b']..sort()).join('&'));
    final outline = doc.listIn('polyline', doc.steps.first).single;
    void hit(ShapeRef r) => part.grab!([ShapeHit(r, r.of, (x: 0, y: 0, z: 0), 0)]);
    StepStatus status(int step) => doc.partState.step(step)!.status;

    // What fits what.
    List<String> kinds(List<int> ids, List<ShapeRef> shapes) =>
        [for (final o in featureOffers(doc, ids, shapes)) o.kind.name];
    expect(kinds([box], []), ['pattern', 'mirror']);
    expect(kinds([box], [face('end')]), ['hole', 'shell', 'draft']);
    expect(kinds([box], [edge('end', '$outline:s1')]), ['fillet', 'chamfer']);
    expect(kinds([box], [face('end'), edge('end', '$outline:s1')]), isEmpty);

    editor.start(featureOffers(doc, [box], [edge('end', '$outline:s1')]).first, 'Add Fillet');
    final fillet = doc.steps.last;
    await built();
    expect(status(fillet), StepStatus.built);
    hit(edge('end', '$outline:s2'));
    await built();
    expect(editor.references, hasLength(2));
    expect(status(fillet), StepStatus.built);
    // Not on what it makes itself.
    hit(ShapeRef(kind: 'edge', of: box, name: '$fillet/round&$extrude/end'));
    await settle(tester);
    expect(find.byKey(const Key('featureMessage')), findsOneWidget);
    expect(editor.references, hasLength(2));
    await tester.tap(find.descendant(of: find.byKey(const Key('feature-ref-1')), matching: find.byIcon(Icons.clear)));
    await settle(tester);
    expect(editor.references, hasLength(1));
    // Too large for the box: the bar says so.
    editor.change(() => doc.setNumber(fillet, 'radius', 500));
    await built();
    await settle(tester);
    expect(status(fillet), StepStatus.failed);
    expect(find.byKey(const Key('featureMessage')), findsOneWidget);
    editor.change(() => doc.setNumber(fillet, 'radius', 3));
    editor.done();
    expect(doc.undoLabel, 'Add Fillet');
    await built();

    // A sketch on the box's top adds to it; cut, new and back again.
    final sketch = plate(s, face: face('end'), size: 30);
    await built();
    editor.start(featureOffers(doc, [sketch], []).first, 'Add Extrude');
    final boss = doc.steps.last;
    await settle(tester);
    expect(doc.getString(boss, 'result'), 'add');
    expect(doc.getRef(boss, 'body').id, box);
    await choose(tester, 'result', 'new');
    expect(s.bodies, hasLength(2));
    await choose(tester, 'result', 'cut');
    expect(s.bodies, [box]);
    expect(doc.getRef(boss, 'body').id, box);
    await tap(tester, 'feature-reverse');
    await built();
    expect(status(boss), StepStatus.built);
    await choose(tester, 'extent', 'to_face');
    expect(editor.wanting, 'target');
    expect(doc.getString(boss, 'extent'), 'length');
    hit(face('start'));
    await built();
    expect(doc.getString(boss, 'extent'), 'to_face');
    expect(status(boss), StepStatus.built);
    expect(tester.takeException(), isNull);

    // Off to Draft: it stays, as one step, its sketch hidden.
    s.mode = WorkMode.draft;
    await settle(tester);
    expect(editor.active, isFalse);
    expect(doc.getBool(sketch, 'visible'), isFalse);
    expect(doc.undoLabel, 'Add Extrude');
  }, skip: engineSkip);

  testWidgets('holes, patterns, mirror, sweep, loft and slanted faces', (tester) async {
    final s = await start(tester, size: const Size(1280, 1000));
    final doc = s.document;
    final box = s.addBox('Box'); // 120 x 80 x 40
    final extrude = doc.steps.last;
    Future<void> built() async {
      await settleUntil(tester, () => !doc.partBusy, 'the solids');
      await settle(tester);
    }

    await built();
    final part = partOf(tester), editor = part.editor;
    ShapeRef face(String name) => ShapeRef(kind: 'face', of: box, name: '$extrude/$name');
    final outline = doc.listIn('polyline', doc.steps.first).single;
    void hit(ShapeRef r, [int? owner]) => part.grab!([ShapeHit(r, owner ?? r.of, (x: 0, y: 0, z: 0), 0)]);
    Future<void> isBuilt(int step) async {
      await built();
      final state = doc.partState.step(step)!;
      expect(state.message, isEmpty);
      expect(state.status, StepStatus.built);
    }

    Future<double> volume() async => (await tester.runAsync(() => doc.measure([PartController.bodyRef(box)]).result))!.volume!;

    // On a face: first its points are drawn, then Hole.
    part.select([face('end')], [box]);
    await settle(tester);
    await tap(tester, 'offer-hole');
    final d = draftOf(tester);
    expect(s.sketch, isNot(0));
    expect(d.tool!.kind, DraftToolKind.point);
    d
      ..submit('20,20')
      ..escape();
    final points = s.sketch;
    await tap(tester, 'finishSketch');
    await built();
    expect(find.byKey(const Key('offer-extrude')), findsNothing);
    await tap(tester, 'offer-hole');
    final hole = doc.steps.last;
    await isBuilt(hole);
    expect(await volume(), closeTo(120 * 80 * 40 - math.pi * 2.75 * 2.75 * 40, 1e-3)); // M5, normal
    await choose(tester, 'size', 'M6');
    expect(doc.getNumber(hole, 'diameter'), 6.6);
    await choose(tester, 'kind', 'counterbore');
    expect(doc.getNumber(hole, 'head_diameter'), 11);
    await choose(tester, 'fit', 'thread');
    expect(doc.getNumber(hole, 'diameter'), 5);
    expect(doc.getString(hole, 'thread'), 'M6');
    await choose(tester, 'extent', 'depth');
    await isBuilt(hole);
    expect(editor.handle!.property, 'depth');
    await choose(tester, 'kind', 'countersink');
    expect(doc.getNumber(hole, 'head_diameter'), 13.44);
    await choose(tester, 'kind', 'plain');
    await isBuilt(hole);
    expect(tester.takeException(), isNull);
    await tap(tester, 'featureDone');
    expect(doc.getBool(points, 'visible'), isFalse);
    expect(doc.undoLabel, 'Add Hole');

    // Chosen in the tree, it can be repeated.
    s.selected = hole;
    await settle(tester);
    await tap(tester, 'offer-pattern');
    final row = doc.steps.last;
    await isBuilt(row);
    expect(doc.getRefs(row, 'steps'), [hole]);
    await tester.enterText(find.byKey(Key('prop-count-$row')), '4');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await tester.enterText(find.byKey(Key('prop-count2-$row')), '2');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await isBuilt(row);
    await choose(tester, 'along2', 'shape');
    expect(editor.wanting, 'along2');
    expect(find.text('Tap a straight or round edge, or a face'), findsOneWidget);
    hit(face('$outline:s0')); // the front: its normal
    expect(doc.getString(row, 'axis2'), 'shape');
    await tap(tester, 'feature-reverse2');
    await isBuilt(row);
    await choose(tester, 'kind', 'circular');
    expect(doc.getString(row, 'axis'), 'z');
    await tester.tap(find.byKey(const Key('feature-wholeBody')));
    await built();
    expect(doc.getRefs(row, 'steps'), isEmpty);
    await tap(tester, 'featureCancel');
    expect(doc.exists(row), isFalse);

    // The whole box, mirrored in its own side.
    await built();
    final was = await volume();
    part.select(const [], [box]);
    await settle(tester);
    await tap(tester, 'offer-mirror');
    final mirror = doc.steps.last;
    hit(face('$outline:s1'));
    await isBuilt(mirror);
    expect(await volume(), closeTo(2 * was, 1e-3));
    await tap(tester, 'featureDone');

    // Slanted sides, their foot as it is.
    part.select([face('$outline:s0')], [box]);
    await settle(tester);
    await tap(tester, 'offer-draft');
    final draft = doc.steps.last;
    await isBuilt(draft);
    await choose(tester, 'plane', 'face');
    hit(face('end'));
    await isBuilt(draft);
    await tap(tester, 'featureDone');

    // A ring's outline along a path, and one through two outlines.
    int drawn(String type, void Function(int id) set, {String plane = 'xy', String offset = ''}) {
      final sketch = s.addSketch('Sketch', plane: plane, offset: offset);
      s.edit('Curve', () {
        final id = doc.createEntity(type);
        doc.setRef(id, 'owner', EntityRef(sketch));
        set(id);
      });
      s.finishSketch();
      return sketch;
    }

    final path = drawn('line', (id) => doc.setPoint(id, 'end', const Point2(0, 60)), plane: 'xz');
    final ring = drawn('circle', (id) => doc.setNumber(id, 'radius', 4));
    await built();
    await tap(tester, 'offer-sweep');
    final sweep = doc.steps.last;
    expect(doc.getRef(sweep, 'path').id, path);
    expect(doc.getRef(sweep, 'sketch').id, ring);
    await isBuilt(sweep);
    await tap(tester, 'featureDone');
    expect(doc.getBool(path, 'visible'), isFalse);

    final low = drawn('circle', (id) => doc.setNumber(id, 'radius', 30), offset: '100');
    final high = drawn('circle', (id) => doc.setNumber(id, 'radius', 10), offset: '150');
    final top = drawn('circle', (id) => doc.setNumber(id, 'radius', 10), offset: '180');
    await built();
    part.select(const [], [low, high]);
    await settle(tester);
    await tap(tester, 'offer-loft');
    final loft = doc.steps.last;
    await isBuilt(loft);
    hit(ShapeRef(kind: 'area', of: top, name: ''), top);
    expect(doc.getRefs(loft, 'sections'), [low, high, top]);
    await tap(tester, 'feature-ruled');
    await isBuilt(loft);
    await tap(tester, 'featureDone');
    expect(s.bodies, hasLength(3));

    // The tree shows them all, and their numbers are among the properties.
    await tap(tester, 'objectsTab');
    expect(find.byKey(Key('step-row-$mirror')), findsOneWidget);
    s.selected = draft;
    await settle(tester);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  /// A box with its top edge rounded and a boss: sketch, extrude, fillet, sketch, extrude.
  Future<(int, List<int>)> sample(WidgetTester tester, DocumentSession s) async {
    final doc = s.document;
    final box = s.addBox('Box');
    final [base, extrude] = doc.steps;
    final outline = doc.listIn('polyline', base).single;
    final names = ['$extrude/$outline:s0', '$extrude/end']..sort();
    late int fillet, boss;
    s.edit('Fillet', () {
      fillet = doc.createEntity('fillet');
      doc
        ..setRef(fillet, 'body', EntityRef(box))
        ..setShapes(fillet, 'edges', [ShapeRef(kind: 'edge', of: box, name: names.join('&'))]);
    });
    final sketch = plate(s, size: 30);
    s.edit('Boss', () {
      final body = doc.createEntity('body');
      boss = doc.createEntity('extrude');
      doc
        ..setRef(boss, 'sketch', EntityRef(sketch))
        ..setRef(boss, 'body', EntityRef(body))
        ..setString(boss, 'result', 'new')
        ..setNumber(boss, 'length', 70);
    });
    await settleUntil(tester, () => !doc.partBusy, 'the solids');
    final steps = [base, extrude, fillet, sketch, boss];
    expect(doc.steps, steps);
    return (box, steps);
  }

  testWidgets('the tree: rename, suppress, delete, and what goes wrong', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    final (box, steps) = await sample(tester, s);
    final [base, extrude, fillet, sketch, boss] = steps;
    Future<void> built() => settleUntil(tester, () => !doc.partBusy, 'the solids');
    Future<void> act(int step, String action) async {
      await tap(tester, 'step-menu-$step');
      await tap(tester, 'step-$action');
      await built();
    }

    await tap(tester, 'objectsTab');
    for (final id in steps) {
      expect(find.byKey(Key('step-row-$id')), findsOneWidget);
    }
    expect(find.byKey(Key('object-$box')), findsOneWidget);
    expect(find.text('Everything is built'), findsOneWidget);

    await act(fillet, 'rename');
    await tester.enterText(find.byKey(const Key('askText')), 'Soft edge');
    await tap(tester, 'askTextOk');
    expect(s.nameOf(fillet), 'Soft edge');
    expect(find.text('Soft edge'), findsOneWidget);

    await act(fillet, 'suppress');
    expect(doc.partState.step(fillet)!.status, StepStatus.suppressed);
    expect(find.text('Suppressed'), findsOneWidget);
    expect(doc.undoLabel, 'Suppress Soft edge');
    await tap(tester, 'step-menu-$fillet');
    expect(find.byKey(const Key('step-edit')), findsNothing);
    await tap(tester, 'step-suppress');
    await built();
    expect(doc.partState.step(fillet)!.status, StepStatus.built);

    // Something wrong is marked in the tree and said over the view, which leads to the step.
    expect(find.byKey(const Key('partProblem')), findsNothing);
    s.edit('Radius', () => doc.setNumber(fillet, 'radius', 500));
    await built();
    await settle(tester);
    expect(find.byKey(Key('step-message-$fillet')), findsOneWidget);
    expect(find.textContaining('Soft edge: '), findsOneWidget);
    await tap(tester, 'partProblem');
    expect(s.selected, fillet);
    await tap(tester, 'propertiesTab');
    expect(find.byKey(Key('step-error-$fillet')), findsOneWidget);
    expect(find.byKey(Key('editFeature-$fillet')), findsOneWidget);
    s.undo();
    await built();
    await settle(tester);
    expect(find.byKey(const Key('partProblem')), findsNothing);
    await tap(tester, 'objectsTab');

    await tap(tester, 'visible-$sketch');
    expect(doc.getBool(sketch, 'visible'), isFalse);
    // Bodies are hidden the same way.
    await tap(tester, 'visible-$box');
    expect(doc.getBool(box, 'visible'), isFalse);
    s.undo();
    await settle(tester);

    // Deleting the extrude takes the fillet on it, after asking.
    await act(extrude, 'delete');
    expect(find.textContaining('Soft edge'), findsNWidgets(2));
    await tester.tap(find.text('Cancel'));
    await tabs(tester);
    expect(doc.exists(extrude), isTrue);
    await act(extrude, 'delete');
    await tap(tester, 'deleteStep');
    await built();
    expect(doc.steps, [base, sketch, boss]);
    s.undo();
    await built();
    expect(doc.steps, steps);
    // The boss alone goes at once, and its sketch shows again.
    await settle(tester);
    await act(boss, 'delete');
    expect(doc.exists(boss), isFalse);
    expect(doc.getBool(sketch, 'visible'), isTrue);

    await act(fillet, 'edit');
    expect(partOf(tester).editor.step, fillet);
    // Another change ends the editing; a sketch opens for drawing.
    await act(base, 'edit');
    expect(find.byType(FeatureOffers), findsNothing);
    expect(s.sketch, base);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('the tree: steps and the rollback bar are dragged', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    final (_, steps) = await sample(tester, s);
    final [base, extrude, fillet, sketch, boss] = steps;
    Future<void> built() => settleUntil(tester, () => !doc.partBusy, 'the solids');
    await tap(tester, 'objectsTab');

    /// Drags a row by its handle, to just above another one or (`below`) just under it.
    Future<void> drag(String row, String to, {bool below = false}) async {
      final from = tester.getCenter(
        find.descendant(of: find.byKey(Key(row)), matching: find.byIcon(Icons.drag_handle)),
      );
      final target = tester.getRect(find.byKey(Key(to)));
      final up = target.top < from.dy;
      final y = below ? target.bottom + (up ? 4 : -4) : target.top + (up ? 4 : -4);
      final g = await tester.startGesture(from);
      await tester.pump(const Duration(milliseconds: 100));
      for (var i = 1; i <= 10; i++) {
        await g.moveTo(Offset(from.dx, from.dy + (y - from.dy) * i / 10));
        await tester.pump(const Duration(milliseconds: 40));
      }
      await g.up();
      await tabs(tester);
      await built();
      await settle(tester);
    }

    // The bar goes above the fillet: what follows isn't built.
    await drag('rollbackBar', 'step-row-$fillet');
    expect(doc.rollback, fillet);
    expect(doc.partState.step(extrude)!.status, StepStatus.built);
    expect(doc.partState.step(boss)!.status, StepStatus.waiting);
    expect(find.byKey(const Key('rolledBack')), findsOneWidget);
    expect(doc.undoLabel, 'Move rollback bar');
    await tap(tester, 'rollToEnd');
    await built();
    expect(doc.rollback, 0);
    expect(find.byKey(const Key('rolledBack')), findsNothing);

    // The boss's sketch goes before the fillet; the boss itself can't go before its sketch.
    await drag('step-row-$sketch', 'step-row-$fillet');
    expect(doc.steps, [base, extrude, sketch, fillet, boss]);
    expect(doc.undoLabel, startsWith('Move Sketch'));
    final before = doc.revision;
    await drag('step-row-$boss', 'step-row-$sketch');
    expect(doc.revision, before);
    expect(find.byKey(const Key('treeRefused')), findsOneWidget);
    expect(doc.steps, [base, extrude, sketch, fillet, boss]);

    // Under the bar, a step waits; from under it, it is built.
    await drag('step-row-$boss', 'rollbackBar', below: true);
    expect(find.byKey(const Key('treeRefused')), findsNothing);
    expect(doc.rollback, boss);
    expect(doc.steps, [base, extrude, sketch, fillet, boss]);
    s.undo();
    expect(doc.rollback, 0);

    // Before a step, from its menu, and back through the notice.
    await settle(tester);
    await tap(tester, 'step-menu-$fillet');
    await tap(tester, 'step-rollTo');
    await built();
    expect(doc.rollback, fillet);
    await settle(tester);
    await tap(tester, 'rolledBack');
    expect(doc.rollback, 0);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('sizes of the selection; export as STL and STEP', (tester) async {
    final dialogs = FakeFileDialogs();
    final s = await start(tester, dialogs: dialogs);
    final doc = s.document;
    await tap(tester, 'menu');
    await tap(tester, 'menu-export');
    expect(find.byKey(const Key('menu-export-dxf')), findsOneWidget);
    expect(find.byKey(const Key('menu-export-stl')), findsNothing); // no solids yet
    expect(find.byKey(const Key('menu-export-gltf')), findsNothing);
    await tester.tapAt(const Offset(5, 400));
    await tabs(tester);

    await tap(tester, 'addBox');
    final box = s.bodies.single;
    await settleUntil(tester, () => find.byKey(const Key('measurement')).evaluate().isNotEmpty, 'the sizes');
    expect(find.textContaining('Volume 384000 mm³'), findsOneWidget);
    expect(find.textContaining('Size 120 × 80 × 40 mm'), findsOneWidget);

    // What it is made of, and so what it weighs.
    expect(find.textContaining('Centre 60, 40, 20'), findsOneWidget);
    await tap(tester, 'pick-material-$box');
    await tester.tap(find.byKey(const Key('material-Aluminium')));
    await settleUntil(tester, () => find.textContaining('Mass 1.037 kg').evaluate().isNotEmpty, 'the mass');
    expect(find.textContaining('Centre of mass 60, 40, 20'), findsOneWidget);
    expect(doc.getNumber(box, 'density'), 2700);
    final material = find.descendant(of: find.byKey(Key('prop-material-$box')), matching: find.byType(TextField));
    await tester.enterText(material, 'steel');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settleUntil(tester, () => find.textContaining('Mass 3.014 kg').evaluate().isNotEmpty, 'the new mass');
    expect(doc.getString(box, 'material'), 'Steel');
    s.undo();
    s.undo();
    await settleUntil(tester, () => find.textContaining('Mass').evaluate().isEmpty, 'no mass');

    // Two faces: how far apart, and all their area. It follows the document's units.
    final part = tester.widget<MeasureReadout>(find.byType(MeasureReadout)).part;
    final extrude = doc.steps.last;
    ShapeRef face(String name) => ShapeRef(kind: 'face', of: box, name: '$extrude/$name');
    part.selectAt(face('start'));
    await tap(tester, 'selectSeveral');
    expect(part.several, isTrue);
    part.selectAt(face('end'), add: part.several);
    await settleUntil(tester, () => find.textContaining('Distance 40 mm').evaluate().isNotEmpty, 'the distance');
    expect(find.textContaining('Total area 19200 mm²'), findsOneWidget);
    s.edit('Units', () => doc.setString(AC_ENTITY_DOCUMENT, 'units', 'cm'));
    await settle(tester);
    expect(find.textContaining('Distance 4 cm'), findsOneWidget);
    // It follows the solid too.
    s.setLength('Height', boxPart(doc, box, 'height'), 'length', 55);
    await settleUntil(tester, () => find.textContaining('Distance 5.5 cm').evaluate().isNotEmpty, 'the new distance');
    part.clear();
    await settle(tester);
    expect(find.byKey(const Key('measurement')), findsNothing);

    await tap(tester, 'menu');
    await tap(tester, 'menu-export');
    await tap(tester, 'menu-export-stl');
    expect(find.byKey(const Key('stlSelected')), findsNothing); // no bodies are selected
    await tap(tester, 'stl-coarse');
    await tap(tester, 'stlExport');
    await settleUntil(tester, () => find.textContaining('as STL: 12 triangles').evaluate().isNotEmpty, 'the STL');
    expect(dialogs.exported['Untitled 1.stl']!.length, 84 + 12 * 50);
    for (final (format, file, start, said) in [
      ('iges', 'Untitled 1.igs', ' ' * 72, 'Exported 1 body as IGES'),
      ('gltf', 'Untitled 1.glb', 'glTF', 'Exported 1 object as glTF: 12 triangles'),
      ('obj', 'Untitled 1.zip', 'PK', 'Exported 1 object as OBJ: 12 triangles'),
    ]) {
      await tap(tester, 'menu');
      await tap(tester, 'menu-export');
      await tap(tester, 'menu-export-$format');
      if (format != 'iges') await tap(tester, 'stlExport');
      await settleUntil(tester, () => find.text(said).evaluate().isNotEmpty, format);
      expect(String.fromCharCodes(dialogs.exported[file]!), startsWith(start));
    }

    // What the file lacks is said. Before the second box the first one is all there is.
    s.edit('Box', () => doc.addBox(x: 300));
    s.edit('Roll', () => doc.rollTo(doc.steps.last));
    await tap(tester, 'menu');
    await tap(tester, 'menu-export');
    await tap(tester, 'menu-export-step');
    await settleUntil(tester, () => find.byKey(const Key('exportProblems')).evaluate().isNotEmpty, 'the STEP');
    expect(find.textContaining('Exported 1 body as STEP'), findsOneWidget);
    expect(find.textContaining('rolled back to before'), findsOneWidget);
    expect(String.fromCharCodes(dialogs.exported['Untitled 1.step']!), startsWith('ISO-10303-21;'));
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('measuring the speed gives numbers to copy', (tester) async {
    await start(tester);
    await tap(tester, 'menu');
    await tester.tap(find.text('About'));
    await tabs(tester);
    await tester.ensureVisible(find.byKey(const Key('measureSpeed')));
    await tap(tester, 'measureSpeed');
    expect(find.textContaining('Nothing is sent anywhere'), findsOneWidget);
    await tap(tester, 'speedStart');
    // Without a viewport the rebuild is all there is to measure.
    await settleUntil(tester, () => find.byKey(const Key('speedResults')).evaluate().isNotEmpty, 'the results');
    expect(find.textContaining('Rebuild of 30 features:'), findsOneWidget);
    expect(find.textContaining('frames a second'), findsNothing);
    // Leaving while it measures stops it.
    await tap(tester, 'speedStart');
    await tester.pageBack();
    await settle(tester);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('closing never draws a document that is gone', (tester) async {
    final s = await start(tester);
    await tester.tap(find.text('Draft'));
    await settle(tester);
    final ws = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace;
    draftOf(tester)
      ..submit('line')
      ..submit('0,0')
      ..submit('50,20')
      ..escape();
    s.selected = s.document.list('line').single; // its grips are drawn from the document
    await settle(tester);
    // Frames go on while its files are deleted, and draw everything.
    await tester.runAsync(() async {
      var closed = false;
      final done = ws.close(s).whenComplete(() => closed = true);
      while (!closed) {
        for (final o in tester.allRenderObjects) {
          o.markNeedsPaint();
        }
        await tester.pump();
        await Future<void>.delayed(Duration.zero);
      }
      await done;
    });
    expect(tester.takeException(), isNull);
    expect(s.document.isDisposed, isTrue);
  }, skip: engineSkip);

  testWidgets('a part whose rebuild ended the app opens with nothing built', (tester) async {
    var s = await start(tester);
    await tap(tester, 'addBox');
    final recovery = Directory(p.join(root.path, 'recovery')), saved = p.join(root.path, 'Bracket.aiocad');
    final first = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace;
    await tester.runAsync(() => first.save(s, '', path: saved));
    // The engine has the file while it builds; here it stays, as if it had never finished.
    await settleUntil(tester, () => !s.document.partBusy, 'the solid');
    final building = File(p.join(recovery.path, '${s.recoveryKey}.building'));
    expect(building.existsSync(), isFalse);
    expect(File(p.join(recovery.path, '${s.recoveryKey}.owner')).existsSync(), isTrue);
    final document = File(saved).readAsBytesSync();
    await tester.pumpWidget(const SizedBox());
    building
      ..writeAsBytesSync(document)
      ..setLastModifiedSync(DateTime.now().add(const Duration(seconds: 5)));

    await start(tester);
    final ws = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace;
    final entry = ws.recoveries.single;
    expect((entry.title, entry.unfinished, entry.originalPath), ('Bracket', true, saved));

    // Its own file is no safer to open.
    s = (await tester.runAsync<DocumentSession?>(() => ws.openPath(saved, lookupAppLocalizations(const Locale('en')))))!;
    expect(s.document.rollback, s.document.steps.first);
    await tester.runAsync(() => ws.close(s));

    ws.showHome();
    await settle(tester);
    expect(find.textContaining('Closed while building this part'), findsOneWidget);
    await tester.tap(find.byKey(Key('recover-${entry.key}')));
    await settle(tester);
    s = ws.active!;
    final doc = s.document;
    await settleUntil(tester, () => !doc.partBusy, 'the engine');
    expect(doc.partState.bodies, isEmpty);
    expect(building.existsSync(), isFalse);
    expect(find.byKey(const Key('unfinishedBuild')), findsOneWidget);
    await tap(tester, 'rolledBack'); // build it all after all
    await settleUntil(tester, () => !doc.partBusy && doc.partState.bodies.isNotEmpty, 'the solid');
    expect(find.byKey(const Key('unfinishedBuild')), findsNothing);
    await tester.runAsync(() => ws.close(s));
    expect(recovery.listSync().where((f) => p.basename(f.path).startsWith(entry.key)), isEmpty);
  }, skip: engineSkip);

  testWidgets('the view is cut open by a plane', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    expect(find.byKey(const Key('sectionView')), findsNothing);
    await tap(tester, 'addBox');
    await settleUntil(tester, () => !doc.partBusy, 'the solid');
    final body = s.bodies.single, cut = ShapeRef(kind: 'face', of: body, name: '0/cut');
    Point3? at() {
      try {
        return doc.describeShape(cut).point;
      } on AiocadCoreException {
        return null;
      }
    }

    Future<void> built() => settleUntil(tester, () => !doc.partBusy, 'the cut');
    final high = doc.partState.box!.$2;
    await tap(tester, 'sectionView');
    await built();
    expect(at()!.y, closeTo(high.y / 2, 1e-9));
    await tap(tester, 'section-z');
    await built();
    expect(at()!.z, closeTo(high.z / 2, 1e-9));
    final field = find.descendant(of: find.byKey(const Key('sectionPosition')), matching: find.byType(TextField));
    await tester.enterText(field, '7.5');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await built();
    expect(at()!.z, closeTo(7.5, 1e-9));
    expect(doc.describeShape(cut).direction.z, 1);
    await tap(tester, 'sectionFlip');
    await built();
    expect(doc.describeShape(cut).direction.z, -1);

    // What is only there on screen can be measured, and nothing can be made of it.
    final part = tester.widget<FeatureOffers>(find.byType(FeatureOffers)).part..select([cut], [body]);
    await settleUntil(tester, () => part.measurement != null, 'its area');
    expect(part.measurement!.area, closeTo(high.x * high.y, 1e-6));
    expect(find.byKey(const Key('offer-shell')), findsNothing);
    part.select([ShapeRef(kind: 'face', of: body, name: '${doc.steps.last}/end')], [body]);
    await tabs(tester);
    expect(find.byKey(const Key('offer-shell')), findsOneWidget);
    await tap(tester, 'section-face');
    await built();
    expect(at(), isNull); // along its top nothing is cut
    expect(doc.undoLabel, 'Add box');
    await tap(tester, 'sectionClose');
    await built();
    expect(find.byKey(const Key('sectionBar')), findsNothing);
  }, skip: engineSkip);

  testWidgets('import chooses among the parts of a STEP file', (tester) async {
    final dialogs = FakeFileDialogs();
    final s = await start(tester, dialogs: dialogs);
    final doc = s.document;
    for (var i = 0; i < 3; i++) {
      await tap(tester, 'addBox');
    }
    s.rename('name', s.bodies[1], 'Bracket');
    await settleUntil(tester, () => !doc.partBusy, 'the solids');
    final path = p.join(root.path, 'boxes.stp');
    await tester.runAsync(() => doc.exportStep(path, title: 'x', bodies: s.bodies.sublist(1)).result);

    Future<void> import(PickedDocument file) async {
      dialogs.nextModel = file;
      await tap(tester, 'menu');
      await tap(tester, 'menu-import-model');
      await settleUntil(tester, () => find.byKey(const Key('importDialog')).evaluate().isNotEmpty, 'the dialog');
      await tabs(tester);
    }

    await import(PickedDocument(name: 'boxes.stp', path: path));
    expect(find.text('Import boxes.stp'), findsOneWidget);
    expect(find.text('Bracket'), findsWidgets);
    expect(find.text('All 2 parts'), findsOneWidget);
    await tap(tester, 'importAll'); // none
    expect(tester.widget<FilledButton>(find.byKey(const Key('importGo'))).onPressed, isNull);
    await tap(tester, 'importPart-0');
    await tap(tester, 'importCentre');
    await tap(tester, 'importGo');
    expect(s.bodies, hasLength(4));
    final body = s.selected!, step = doc.steps.last;
    expect(s.nameOf(body), 'Bracket 2');
    expect(doc.entityType(step), 'imported');
    expect(doc.getString(step, 'file'), 'boxes.stp');
    expect(doc.undoLabel, 'Import boxes.stp');
    await settleUntil(tester, () => !doc.partBusy && doc.partState.bodies.contains(body), 'the solid');
    expect(find.text('From boxes.stp'), findsOneWidget);
    await tester.enterText(find.byKey(Key('prop-scale-$step')), '2');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    expect(doc.getNumber(step, 'scale'), 2);

    await import(PickedDocument(name: 'boxes.stp', path: path)); // and cancelled
    await tester.tap(find.text('Cancel'));
    await tabs(tester);
    expect(s.bodies, hasLength(4));
  }, skip: engineSkip);

  testWidgets('a mesh asks for its unit, and is listed, measured and deleted', (tester) async {
    final dialogs = FakeFileDialogs();
    final s = await start(tester, dialogs: dialogs);
    final doc = s.document;
    const tent = 'v 0 0 0\nv 2 0 0\nv 2 2 0\nv 0 2 0\nv 1 1 3\nf 4 3 2 1\nf 1 2 5\nf 2 3 5\nf 3 4 5\nf 4 1 5\n';
    dialogs.nextModel = PickedDocument(name: 'tent.obj', bytes: Uint8List.fromList(tent.codeUnits));
    await tap(tester, 'menu');
    await tap(tester, 'menu-import-model');
    await settleUntil(tester, () => find.byKey(const Key('importDialog')).evaluate().isNotEmpty, 'the dialog');
    await tabs(tester);
    expect(find.text('2 × 2 × 3 mm'), findsOneWidget);
    await tap(tester, 'importUnit');
    await tester.tap(find.text('in').last);
    await tabs(tester);
    expect(find.text('50.8 × 50.8 × 76.2 mm'), findsOneWidget);
    await tap(tester, 'importGo');
    final mesh = s.meshes.single;
    expect(s.selected, mesh);
    await tester.tap(find.text('Tree'));
    await tabs(tester);
    expect(find.text('Meshes'), findsOneWidget);
    expect(find.byKey(Key('object-$mesh')), findsOneWidget);
    await settleUntil(tester, () => !doc.partBusy, 'the mesh');
    final part = tester.widget<FeatureOffers>(find.byType(FeatureOffers)).part;
    await settleUntil(tester, () => part.measurement != null, 'its sizes');
    expect(part.measurement!.volume, closeTo(4 * 25.4 * 25.4 * 25.4, 0.1));
    await tester.tap(find.byTooltip(lookupAppLocalizations(const Locale('en')).deleteWhat('tent')));
    await settle(tester);
    expect(s.meshes, isEmpty);

    // One that can't be read says why, and leaves nothing behind.
    dialogs.nextModel = PickedDocument(name: 'x.stl', bytes: Uint8List.fromList('hello'.codeUnits));
    await tap(tester, 'menu');
    await tap(tester, 'menu-import-model');
    await settleUntil(tester, () => find.text("this isn't an STL file").evaluate().isNotEmpty, 'the reason');
    // Opened from the start screen it is a document of its own.
    final ws = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace;
    final path = p.join(root.path, 'Tent.OBJ');
    File(path).writeAsStringSync(tent);
    ws.chooseModel = (_, _, _) async => null;
    expect(await tester.runAsync(() => ws.openPath(path, lookupAppLocalizations(const Locale('en')))), isNull);
    expect(ws.sessions, hasLength(1));
    ws.chooseModel = (_, _, _) async => const ModelChoice();
    final other = await tester.runAsync(() => ws.openPath(path, lookupAppLocalizations(const Locale('en'))));
    expect((other!.title, other.mode, other.isDirty, other.meshes.length), ('Tent', WorkMode.part, true, 1));
  }, skip: engineSkip);

  testWidgets('on a small phone with its keyboard open the bar still fits', (tester) async {
    final s = await start(tester, size: const Size(320, 640));
    await tap(tester, 'addBox');
    await settleUntil(tester, () => !s.document.partBusy, 'the solid');
    final body = s.bodies.single, block = s.document.steps.last;
    tester.widget<FeatureOffers>(find.byType(FeatureOffers)).part.selectAt(
      ShapeRef(kind: 'face', of: body, name: '$block/end'),
    );
    await settle(tester);
    await tap(tester, 'offer-shell');
    final shell = s.document.steps.last;
    tester.view.viewInsets = const FakeViewPadding(bottom: 280);
    await settle(tester);
    expect(tester.takeException(), isNull);
    await tester.enterText(find.byKey(Key('prop-thickness-$shell')), '500');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settleUntil(tester, () => !s.document.partBusy, 'the solid');
    await settle(tester);
    expect(find.byKey(const Key('featureMessage')), findsOneWidget);
    expect(tester.takeException(), isNull);
    expect(tester.getSize(find.byKey(const Key('viewport'))).height, greaterThan(60));
  }, skip: engineSkip);

  testWidgets('on a phone the bar leaves room for the part', (tester) async {
    final s = await start(tester, size: const Size(390, 844));
    plate(s);
    await settle(tester);
    await tap(tester, 'offer-revolve');
    expect(tester.takeException(), isNull);
    expect(tester.getSize(find.byKey(const Key('viewport'))).height, greaterThan(300));
    final step = s.document.steps.last;
    await settleUntil(tester, () => !s.document.partBusy, 'the solids');
    expect(s.document.partState.step(step)!.status, StepStatus.built);
    await tap(tester, 'featureDone');
    expect(s.document.getBool(s.document.list('sketch').single, 'visible'), isFalse);

    // The tree on its sheet closes for editing.
    await tap(tester, 'objectsSheet');
    await tap(tester, 'step-menu-$step');
    await tap(tester, 'step-edit');
    expect(find.byKey(const Key('objectsPanel')), findsNothing);
    expect(find.byKey(const Key('featureBar')), findsOneWidget);
    await tap(tester, 'featureCancel');
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);
}
