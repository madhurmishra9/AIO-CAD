// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing sheets in the shell (M6): making them, views and their properties, the title block. As
// widget_test.dart, it needs the engine and has no native viewport, so nothing is picked on the
// screen here (integration_test/ does that).
import 'dart:io';

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/grips.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aio_cad/src/model/units.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';

import 'pumps.dart';
import 'support.dart';

void main() {
  final engineSkip = AiocadCore.instance == null;
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_sheet'));
  tearDown(() => root.deleteSync(recursive: true));

  Future<DocumentSession> start(WidgetTester tester, {Size size = const Size(1280, 900)}) async {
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
    await tester.ensureVisible(find.byKey(Key(key)));
    await tester.tap(find.byKey(Key(key)));
    await tabs(tester);
  }

  Future<void> choose(WidgetTester tester, String key, String label) async {
    await tap(tester, key);
    await tester.tap(find.text(label).last);
    await tabs(tester);
  }

  DraftController draftOf(WidgetTester tester) => tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;

  test('scales', () {
    expect([for (final k in [1.0, 50.0, 0.5, 2.5]) formatScale(k)], ['1:1', '1:50', '2:1', '1:2.5']);
    expect([for (final t in ['1:50', '2:1', '20', ' 1 : 2,5 ']) parseScale(t)], [50, 0.5, 20, 2.5]);
    expect([for (final t in ['', 'x', '1:0', '0:1', '1:2:3', '-1:2', '1:1e9']) parseScale(t)], everyElement(isNull));
  });

  testWidgets('a sheet of a part: its views, tabs, paper and title block', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    await tap(tester, 'addBox');
    await tap(tester, 'newSheet');
    await tester.enterText(find.byKey(const Key('sheet-name')), 'Lid');
    await tap(tester, 'sheetCreate');
    await settleUntil(tester, () => s.sheet != 0, 'the sheet');
    final sheet = s.sheet;
    expect(s.nameOf(sheet), 'Lid');
    expect(s.here('view'), hasLength(4));
    expect(s.drawnOn, DrawnOn.sheet);
    expect(find.byKey(const Key('tool-sectionView')), findsOneWidget);
    expect(find.byKey(const Key('tool-line')), findsOneWidget);
    expect(find.byKey(const Key('tool-ruleParallel')), findsNothing);

    // The paper, and its title block's text.
    await choose(tester, 'prop-paper-A3', 'A2');
    expect(doc.sheetsInfo[sheet]!.width, 594);
    final title = doc.sheetsInfo[sheet]!.title;
    expect(title, isNot(0));
    final number = find.descendant(of: find.byKey(Key('field-NUMBER-$title')), matching: find.byType(EditableText));
    await tester.ensureVisible(number);
    await tester.enterText(number, 'A-100');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(doc.getStrings(title, 'fields'), ['NUMBER', 'A-100']);
    await choose(tester, 'prop-title-iso-large', 'ISO, small');
    expect(doc.blockFields(doc.sheetsInfo[sheet]!.title).firstWhere((f) => f.tag == 'NUMBER').text, 'A-100');

    // Tabs: back to the part, and copy, order and delete.
    await tap(tester, 'sheetTab-0');
    expect(s.sheet, 0);
    expect(find.byKey(const Key('addBox')), findsOneWidget);
    await tap(tester, 'sheetTab-$sheet');
    await tap(tester, 'sheetMenu');
    await tap(tester, 'sheet-copy');
    final copy = s.sheet;
    expect(copy, isNot(sheet));
    expect(s.here('view'), hasLength(4));
    await tap(tester, 'sheetMenu');
    await tap(tester, 'sheet-earlier');
    expect([for (final x in doc.sheetsInfo.sheets) x.id], [copy, sheet]);
    await tap(tester, 'sheetMenu');
    await tap(tester, 'sheet-later');
    expect([for (final x in doc.sheetsInfo.sheets) x.id], [sheet, copy]);
    await tap(tester, 'sheetMenu');
    await tap(tester, 'sheet-delete');
    expect(s.sheet, 0);
    expect(doc.sheetsInfo.sheets.single.id, sheet);
    s.undo();
    await settle(tester);
    expect(doc.listIn('view', copy), hasLength(4));
  }, skip: engineSkip);

  testWidgets('views: placed, projected, cut, scaled, moved', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    await tap(tester, 'addBox');
    await settleUntil(tester, () => !doc.partBusy, 'the box');
    s.sheet = s.edit('Sheet', () => doc.addSheet(paper: 'A2'));
    await settle(tester);
    expect(find.textContaining('Pick a view tool'), findsOneWidget);
    final d = draftOf(tester);
    d
      ..submit('vb')
      ..submit('200,200');
    final front = s.selected!;
    expect(doc.getNumbers(front, 'axes'), [1, 0, 0, 0, 0, 1]);
    d.submit('vp'); // from the selected one
    expect(d.tool!.prompt, contains('beside'));
    d.submit('400,210');
    final side = s.selected!;
    expect(doc.getPoint(side, 'position'), const Point2(400, 200));
    d
      ..submit('200,80')
      ..enter();
    expect(d.tool, isNull);
    expect(s.here('view'), hasLength(3));

    s.selected = front;
    d
      ..submit('vs')
      ..submit('200,300')
      ..submit('200,100')
      ..submit('500,200');
    final section = s.selected!;
    await settle(tester);
    expect(find.byKey(Key('prop-letter-$section')), findsOneWidget);
    expect(s.nameOf(section), 'Section A-A');

    // The scale of one in line is that of all.
    s.selected = side;
    await settle(tester);
    final scale = find.descendant(of: find.byKey(Key('prop-scale-$side')), matching: find.byType(EditableText));
    await tester.enterText(scale, '1:2');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect([for (final v in s.here('view')) doc.getNumber(v, 'scale')], everyElement(2));

    // Its grip moves it, and those in line follow.
    final grip = gripsOf(doc, front).single;
    s.edit('Move', () => grip.apply(doc, grip.at + const Point2(10, 20)));
    expect(doc.getPoint(side, 'position').y, closeTo(220, 1e-9));

    // A body it doesn't show.
    await tap(tester, 'shown-$side');
    final body = s.bodies.single;
    await tap(tester, 'shows-$body');
    expect(doc.getRefs(side, 'hidden'), [body]);
    await tap(tester, 'shows-$body');
    expect(doc.getRefs(side, 'hidden'), isEmpty);

    // What a sheet can't hold, and what only a sheet can.
    d.submit('wall');
    expect(d.message, contains('not on a sheet'));
    d
      ..submit('l')
      ..submit('10,10')
      ..submit('50,10')
      ..escape();
    expect(doc.getRef(s.here('line').single, 'owner').id, s.sheet);
    expect(d.auto, isFalse);
    s.mode = WorkMode.draft;
    await settle(tester);
    expect(s.sheet, 0);
    draftOf(tester).submit('vb');
    expect(draftOf(tester).message, contains('sheet'));
  }, skip: engineSkip);

  testWidgets('a view of the drawing shows more or less of it', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    s.mode = WorkMode.draft;
    s.edit('Line', () => doc.setPoint(doc.createEntity('line'), 'end', const Point2(12000, 9000)));
    await settle(tester);
    await tap(tester, 'newSheet');
    await choose(tester, 'sheet-scale', '1:100');
    await tap(tester, 'sheetCreate');
    final view = s.here('view').single;
    expect(doc.getNumber(view, 'scale'), 100);
    final area = doc.viewArea(view);
    expect(area.max.x - area.min.x, closeTo(130, 1e-6));
    // Its lower left corner 30 mm in: what shows stays where it is on the paper.
    final corner = gripsOf(doc, view)[1];
    Point2 onPaper() {
      final at = doc.getPoint(view, 'position'), target = doc.getPoint(view, 'target');
      return at + (const Point2(0, 0) - target) * (1 / doc.getNumber(view, 'scale'));
    }

    final before = onPaper();
    s.edit('Crop', () => corner.apply(doc, corner.at + const Point2(30, 0)));
    expect(doc.getNumber(view, 'width'), closeTo(100, 1e-6));
    expect((onPaper() - before).x, closeTo(0, 1e-9));
    s.selected = view;
    await settle(tester);
    await choose(tester, 'scales', '1:200');
    expect(doc.getNumber(view, 'width'), closeTo(50, 1e-6));
  }, skip: engineSkip);

  testWidgets('phones: a list of sheets', (tester) async {
    final s = await start(tester, size: const Size(400, 800));
    expect(find.byKey(const Key('sheetList')), findsNothing);
    await tap(tester, 'menu');
    await tap(tester, 'menu-new-sheet');
    await tap(tester, 'sheetCreate');
    final sheet = s.sheet;
    expect(sheet, isNot(0));
    await tap(tester, 'sheetList');
    await tap(tester, 'sheetTab-0');
    expect(s.sheet, 0);
    await tap(tester, 'sheetList');
    await tap(tester, 'sheetTab-$sheet');
    expect(s.sheet, sheet);
    await tap(tester, 'propertiesSheet');
    expect(find.byKey(const Key('sheetProperties')), findsOneWidget);
  }, skip: engineSkip);
}
