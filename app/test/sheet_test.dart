// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing sheets in the shell (M6): making them, views and their properties, the title block. As
// widget_test.dart, it needs the engine and has no native viewport, so nothing is picked on the
// screen here (integration_test/ does that).
import 'dart:io';

import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/grips.dart';
import 'package:aio_cad/src/draft/tools.dart';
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

  Future<DocumentSession> start(
    WidgetTester tester, {
    Size size = const Size(1280, 900),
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
    await tester.ensureVisible(find.byKey(Key(key)));
    await tester.pump();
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

  testWidgets('notes and tables', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    await tap(tester, 'addBox');
    await settleUntil(tester, () => !doc.partBusy, 'the box');
    s.sheet = s.edit('Sheet', () => doc.addSheet(paper: 'A3'));
    await settle(tester);
    final d = draftOf(tester);

    // A leader: two points, Enter, and its text.
    d
      ..submit('le')
      ..submit('50,50')
      ..submit('70,80')
      ..enter();
    await settle(tester);
    await tester.enterText(find.byKey(const Key('textField')), 'Deburr');
    await tester.tap(find.byKey(const Key('textOk')));
    await settle(tester);
    final leader = s.here('leader').single;
    expect(doc.getString(leader, 'text'), 'Deburr');
    expect([for (final p in doc.getPoints(leader, 'points')) (p.x, p.y)], [(50, 50), (70, 80)]);
    expect(d.tool, isNull);
    // Its grips: every point, as it is on nothing that moves.
    expect(gripsOf(doc, leader), hasLength(2));
    s.edit('Move', () => gripsOf(doc, leader).last.apply(doc, const Point2(90, 90)));
    expect(doc.getPoints(leader, 'points').last.x, 90);
    s.selected = leader;
    await settle(tester);
    await choose(tester, 'prop-tip-$leader', 'Dot');
    expect(doc.getString(leader, 'tip'), 'dot');

    // A table: typed into, a row more and a column less, as one step.
    d
      ..submit('tb')
      ..submit('100,200');
    await settle(tester);
    final table = s.selected!;
    await tap(tester, 'editTable-$table');
    await tester.enterText(find.byKey(const Key('tableCell-0-0')), 'Finish');
    await tester.enterText(find.byKey(const Key('tableWidth-0')), '55');
    await tap(tester, 'tableAddRow');
    await tap(tester, 'tableDropColumn-2');
    await tester.enterText(find.byKey(const Key('tableCell-4-1')), 'last');
    await tester.enterText(find.byKey(const Key('tableWidth-1')), 'wide');
    await tap(tester, 'tableApply');
    expect(find.byKey(const Key('tableError')), findsOneWidget);
    await tester.enterText(find.byKey(const Key('tableWidth-1')), '20');
    await tap(tester, 'tableApply');
    expect(doc.getNumbers(table, 'columns'), [55, 20]);
    expect(doc.getStrings(table, 'cells'), ['Finish', '', '', '', '', '', '', '', '', 'last']);
    s.undo();
    await settle(tester);
    expect(doc.getStrings(table, 'cells'), everyElement(''));
    // A parts list fills itself in.
    d
      ..submit('tb')
      ..submit('Bodies')
      ..submit('200,200');
    await settle(tester);
    expect(doc.getString(s.selected!, 'source'), 'bodies');
    expect(find.byKey(Key('editTable-${s.selected}')), findsNothing);

    // Dimensions on the paper itself are its millimetres.
    d
      ..submit('dli')
      ..submit('10,10')
      ..submit('60,30')
      ..submit('30,60');
    final dim = s.here('dimension').single;
    expect(doc.dimensionText(dim).value, 50);
    // Automatic ones need a view of the part.
    final view = s.edit('View', () => doc.addPartView(s.sheet, 'top', const Point2(200, 100)));
    s.selected = view;
    d.submit('vd');
    await settle(tester);
    expect(s.here('dimension'), hasLength(3));
    s.selected = view;
    d.submit('vd');
    expect(d.message, contains('Nothing more'));
  }, skip: engineSkip);

  testWidgets('dimensions by what is clicked in a view', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    await tap(tester, 'addBox');
    await settleUntil(tester, () => !doc.partBusy, 'the box');
    s.sheet = s.edit('Sheet', () => doc.addSheet(paper: 'A3'));
    final view = s.edit('View', () => doc.addPartView(s.sheet, 'front', const Point2(200, 100), scale: 2));
    await settle(tester);
    // Without a viewport nothing is drawn: this one says what would be.
    final seen = _Seen(view);
    final d = DraftController(host: _Eyes(draftOf(tester).host, seen), viewport: seen, evaluate: draftOf(tester).evaluate);
    addTearDown(d.dispose);
    const ref = ShapeRef(kind: 'edge', of: 1, name: 'x');
    ShapeRef edge(String name) => ShapeRef(kind: ref.kind, of: s.bodies.single, name: name);
    final target = doc.getPoint(view, 'target');
    SheetShape line(String name, Point2 a, Point2 b, [double radius = 0]) => SheetShape(
      view: view,
      ref: edge(name),
      kind: SheetShapeKind.line,
      a: target + a,
      b: target + b,
      radius: radius,
    );
    int made() => s.here('dimension').last;
    void measure(String command, List<(SheetShape?, String)> clicks) {
      d.submit(command);
      for (final (shape, at) in clicks) {
        seen.shape = shape;
        d.submit(at);
      }
      expect(d.tool, isNull, reason: '$command: ${d.message}');
    }

    // Two level edges, 40 apart: at the end nearer to where it goes; true size at 1:2.
    final low = line('low', const Point2(-60, -20), const Point2(60, -20));
    final high = line('high', const Point2(-60, 20), const Point2(60, 20));
    measure('dal', [(low, '200,90'), (high, '200,110'), (null, '240,100')]);
    expect(doc.getString(made(), 'kind'), 'aligned');
    expect(doc.dimensionText(made()).value, closeTo(40, 1e-9));
    expect(doc.getShapes(made(), 'shapes'), [low.ref, high.ref]);
    expect(doc.getPoints(made(), 'points').first.x, closeTo(target.x + 60, 1e-9));
    // One edge, and where it goes.
    measure('dli', [(low, '200,90'), (null, '200,80')]);
    expect(doc.dimensionText(made()).text, '120');
    // A hole from the side: across it.
    measure('dli', [(line('hole', const Point2(0, -20), const Point2(0, 20), 15), '207.5,100'), (null, '200,120')]);
    expect(doc.dimensionText(made()).text, 'Ø30');
    // An angle, on the side it was clicked.
    final steep = line('steep', const Point2(-60, -20), const Point2(-20, 20));
    measure('dan', [(low, '200,90'), (steep, '175,95'), (null, '190,95')]);
    expect(doc.dimensionText(made()).value, closeTo(45, 1e-9));
    // What doesn't go together.
    void refused(String command, List<(SheetShape?, String)> clicks, String why) {
      d.submit(command);
      for (final (shape, at) in clicks) {
        seen.shape = shape;
        d.submit(at);
      }
      expect(d.message, contains(why));
      d.escape();
    }

    refused('dal', [(low, '200,90'), (steep, '175,95')], 'parallel');
    refused('ddi', [(low, '200,90')], 'round');
    refused('dal', [(null, '200,90')], 'edge');
    refused('dor', [(low, '200,90')], 'corner');

    // One whose edge is gone gets another, and keeps its text.
    final lost = made();
    s.edit('Lose it', () {
      doc
        ..setShapes(lost, 'shapes', const [])
        ..setBool(lost, 'lost', true)
        ..setString(lost, 'text', 'about <>');
    });
    s.selected = lost;
    await settle(tester);
    expect(find.byKey(Key('dimLost-$lost')), findsOneWidget);
    measure('dre', [(low, '200,90'), (steep, '175,95'), (null, '190,95')]);
    expect(doc.getBool(lost, 'lost'), isFalse);
    expect(doc.getShapes(lost, 'shapes'), hasLength(2));
    expect(doc.dimensionText(lost).text, startsWith('about 45'));
    // Only what isn't on the part has a grip.
    expect(gripsOf(doc, lost), hasLength(1));
  }, skip: engineSkip);

  testWidgets('sheets as a PDF: all of them, or this one', (tester) async {
    final dialogs = FakeFileDialogs();
    final s = await start(tester, dialogs: dialogs);
    final doc = s.document;
    await tap(tester, 'addBox');
    await settleUntil(tester, () => !doc.partBusy, 'the box');
    Future<void> menu() async {
      await tester.tap(find.byTooltip('More'));
      await tabs(tester);
    }

    await menu();
    await tap(tester, 'menu-export');
    expect(find.byKey(const Key('menu-export-dxf')), findsOneWidget);
    expect(find.byKey(const Key('menu-export-pdf')), findsNothing); // a part isn't a page
    await tester.tapAt(Offset.zero);
    await tabs(tester);
    for (final paper in ['A3', 'A4']) {
      s.sheet = s.edit('Sheet', () => doc.addSheet(paper: paper, content: 'part'));
    }
    await settle(tester);
    String text(List<int> bytes) => String.fromCharCodes(bytes);
    Future<String> export() async {
      dialogs.exported.clear();
      await tap(tester, 'pdf-export');
      await settleUntil(tester, () => dialogs.exported.isNotEmpty, 'the PDF');
      await settle(tester);
      return text(dialogs.exported.values.single);
    }

    await menu();
    await tap(tester, 'menu-export');
    await tap(tester, 'menu-export-pdf');
    expect(await export(), allOf(contains('/Count 2'), contains('1190.551 841.89'), contains('841.89 595.276')));
    expect(find.textContaining('2 pages'), findsOneWidget);
    await menu();
    await tap(tester, 'menu-export');
    await tap(tester, 'menu-export-pdf');
    await tester.tap(find.text('This sheet'));
    await tap(tester, 'pdf-monochrome');
    expect(await export(), allOf(contains('/Count 1'), isNot(contains('1190.551'))));
    // One of them as another format.
    tester.state<ScaffoldMessengerState>(find.byType(ScaffoldMessenger)).clearSnackBars();
    await menu();
    await tap(tester, 'menu-export');
    await tap(tester, 'menu-export-svg');
    expect(await export(), allOf(contains('<svg'), contains('width="297mm" height="210mm"')));
    expect(find.textContaining('exported as SVG'), findsOneWidget);
  }, skip: engineSkip);

  testWidgets('a title block of your own', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    s.mode = WorkMode.draft;
    await settle(tester);
    final d = draftOf(tester);
    d
      ..submit('rec')
      ..submit('0,0')
      ..submit('100,30')
      ..submit('att')
      ..submit('5,5');
    await settle(tester);
    await tester.enterText(find.byKey(const Key('askText')), 'CLIENT');
    await tester.tap(find.byKey(const Key('askTextOk')));
    await settle(tester);
    final field = doc.list('field').single;
    expect(doc.getString(field, 'tag'), 'CLIENT');
    s.edit('Text', () => doc.setString(field, 'text', 'nobody yet'));
    s.edit('Block', () {
      final block = doc.createEntity('block', name: 'Ours');
      doc.setPoint(block, 'base', const Point2(100, 0));
      for (final id in [...doc.list('polyline'), field]) {
        doc.setRef(id, 'owner', EntityRef(block));
      }
    });
    await tap(tester, 'newSheet');
    await choose(tester, 'sheet-title', 'Ours');
    await tap(tester, 'sheetCreate');
    final title = doc.sheetsInfo[s.sheet]!.title;
    expect(doc.blockFields(title).single.text, 'nobody yet');
    final client = find.descendant(of: find.byKey(Key('field-CLIENT-$title')), matching: find.byType(EditableText));
    await tester.ensureVisible(client);
    await tester.enterText(client, 'Asha');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
    expect(doc.blockFields(title).single.text, 'Asha');
  }, skip: engineSkip);
}

/// A viewport that says what is at a point of the sheet.
class _Seen extends AiocadViewportController {
  _Seen(this.view);

  final int view;
  SheetShape? shape;

  @override
  SheetShape? sheetShapeAt(Point2 paper, double tolerance) => shape;
  @override
  int viewAt(Point2 paper) => view;
}

/// The app's own host, with another viewport.
class _Eyes implements ToolHost {
  _Eyes(this._host, this.viewport);

  final ToolHost _host;
  @override
  final AiocadViewportController viewport;
  @override
  DocumentSession get session => _host.session;
  @override
  AppLocalizations get strings => _host.strings;
  @override
  double get pixelSize => 0.1;
  @override
  dynamic noSuchMethod(Invocation invocation) => throw UnimplementedError('${invocation.memberName}');
}
