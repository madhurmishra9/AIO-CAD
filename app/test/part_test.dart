// SPDX-License-Identifier: GPL-3.0-or-later
// Part mode in the shell: sketches (M5). As widget_test.dart, it needs the engine and has no native
// viewport, so nothing can be picked on the screen here (integration_test/ does that).
import 'dart:io';

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/tools.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

import 'pumps.dart';
import 'support.dart';

void main() {
  final engineSkip = AiocadCore.instance == null;
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_part'));
  tearDown(() => root.deleteSync(recursive: true));

  /// The app with a new, empty document.
  Future<DocumentSession> start(WidgetTester tester, {Size size = const Size(1280, 800)}) async {
    tester.view.physicalSize = size;
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final services = await tester.runAsync(() => testServices(root: root));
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
}
