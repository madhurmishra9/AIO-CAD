// SPDX-License-Identifier: GPL-3.0-or-later
// The M3 Plan flow on every platform: acceptance test 1 of the brief, scripted. A 20 ft × 30 ft
// plot facing west; 9 in outer walls with their outer faces on the plot line and 4.5 in inner
// walls, making two bedrooms, a kitchen and a toilet; doors and windows; the rooms named and their
// carpet areas read from the schedule; the 3D preview; a 1:100 PDF on A3 and an R2013 DXF; save,
// close and reopen. Points are typed: the M2 draft flow covers picking and snapping by tapping.
//
//   xvfb-run -a flutter test integration_test/plan_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/plan_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/plan_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/plan/preview_3d.dart';
import 'package:aio_cad/src/plan/site.dart';
import 'package:aio_cad/src/ui/pdf_ui.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart' show LogicalKeyboardKey;
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../test/support.dart';

/// --dart-define=AIOCAD_TEST_PHONE=true runs the phone variant on a desktop.
const testPhone = bool.fromEnvironment('AIOCAD_TEST_PHONE');

/// --dart-define=AIOCAD_EXPECT_NO_VIEWPORT=true: the platform has no viewport (KNOWN_GAPS G13, G25).
const expectNoViewport = bool.fromEnvironment('AIOCAD_EXPECT_NO_VIEWPORT');

/// --dart-define=AIOCAD_SAVE_PLAN_TO=PATH: also copies the saved plan there (desktop only). That
/// is how tests/fixtures/plan/house_20x30.aiocad, which the screenshot checks open, is made.
const savePlanTo = String.fromEnvironment('AIOCAD_SAVE_PLAN_TO');

/// --dart-define=AIOCAD_SCREENSHOTS=true: at the 2D plan and at the 3D preview, writes the view's
/// name to a file `aiocad_shot` in the test's folder and holds the screen still until a watcher
/// deletes it, after taking a screenshot (tools/ci/android_emulator_check.sh; at most 20 s). A
/// file, not printed output: on Android `flutter test` relays what the test prints only at the end.
const screenshots = bool.fromEnvironment('AIOCAD_SCREENSHOTS');

const inch = 25.4;
const sqft = 304.8 * 304.8;

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('plot, walls, openings, rooms and areas, 3D, PDF at 1:100, DXF, save and reopen', (tester) async {
    expect(AiocadCore.instance, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    final mobile = testPhone || Platform.isAndroid || Platform.isIOS;
    if (testPhone) {
      tester.view.physicalSize = const Size(390, 844) * tester.view.devicePixelRatio;
      addTearDown(tester.view.resetPhysicalSize);
    }
    final root = Directory.systemTemp.createTempSync('aiocad_plan_flow');
    addTearDown(() => root.deleteSync(recursive: true));
    final dialogs = FakeFileDialogs(savesInAppStorage: mobile);

    Future<void> settle([int rounds = 6]) async {
      for (var i = 0; i < rounds; i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    Future<void> waitFor(bool Function() done, String what, {int tenths = 150}) async {
      for (var i = 0; i < tenths && !done(); i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
      expect(done(), isTrue, reason: 'timed out waiting for $what');
    }

    final services = await testServices(root: root, dialogs: dialogs);
    await tester.pumpWidget(AiocadApp(services: services));
    await settle();
    final app = tester.state<AiocadAppState>(find.byType(AiocadApp));

    await tester.tap(find.byKey(const Key('newDocument')));
    await settle();
    await tester.tap(find.text('Plan'));
    await settle();
    var s = app.workspace.active!;
    final doc = s.document;
    final vp = tester.widget<DraftViewport>(find.byType(DraftViewport)).viewport;

    // Feet and inches: plain numbers are inches, the wall presets 9 in and 4.5 in, areas in ft².
    await tester.tap(find.byKey(const Key('menu')));
    await settle();
    await tester.ensureVisible(find.byKey(const Key('menu-units'))); // it scrolls on small screens
    await tester.pump();
    await tester.tap(find.byKey(const Key('menu-units')));
    await settle();
    await tester.tap(find.byKey(const Key('unit-ft-in')));
    await settle();
    expect(s.units, 'ft-in');

    if (find.byKey(const Key('commandField')).evaluate().isEmpty) {
      await tester.tap(find.byKey(const Key('keyboardToggle'))); // phones: the command line on demand
      await settle();
    }

    Future<void> type(String text) async {
      final field = find.byKey(const Key('commandField'));
      final editable = tester.state<EditableTextState>(find.descendant(of: field, matching: find.byType(EditableText)));
      if (!editable.widget.focusNode.hasFocus) {
        await tester.tap(field);
        await settle(2);
      }
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(3);
    }

    Future<void> escape() async {
      await tester.sendKeyEvent(LogicalKeyboardKey.escape);
      await settle(2);
    }

    // Phones show properties in one sheet, and the layers, variables and rooms in another;
    // wider screens show them all as tabs beside the drawing.
    final phone = find.byKey(const Key('propertiesSheet')).evaluate().isNotEmpty;
    Future<void> showPanels(String tab) async {
      if (phone) {
        await tester.tap(find.byKey(Key(tab == 'propertiesTab' ? 'propertiesSheet' : 'layersSheet')));
        await settle(8);
        if (tab == 'propertiesTab') return;
      }
      await tester.tap(find.byKey(Key(tab)));
      await settle();
    }

    Future<void> hidePanels() async {
      if (phone) {
        Navigator.of(tester.element(find.byType(BottomSheet))).pop();
        await settle(8);
      }
    }

    // --- the plot: 20 ft wide, 30 ft deep; its first edge (the bottom) is the front
    await type('plot');
    await type('0,0');
    await type("@20',30'");
    final plot = doc.list('plot').single;
    expect(
      [for (final v in doc.getPoints(plot, 'vertices')) v.point],
      const [Point2(0, 0), Point2(240 * inch, 0), Point2(240 * inch, 360 * inch), Point2(0, 360 * inch)],
    );

    final hasViewport = vp.isReady && vp.error == null;
    if (expectNoViewport) expect(hasViewport, isFalse, reason: 'this platform was expected to have no viewport');
    if (hasViewport) {
      await waitFor(() {
        vp.fitAll();
        final v = vp.view2d.value;
        return (v.worldToScreen(Point2(240 * inch, 360 * inch)) - v.worldToScreen(Point2.zero)).distance > 100;
      }, 'the plot in view');
    }

    // --- west-facing: the front faces west, so north points down the drawing
    s.selection = [plot];
    await showPanels('propertiesTab');
    await tester.tap(find.byKey(Key('prop-facing-$plot')));
    await settle();
    await tester.tap(find.text('West').last);
    await settle();
    expect(doc.getNumber(AC_ENTITY_DOCUMENT, 'north_angle'), closeTo(180, 1e-9));
    expect(facingOf(plotVertices(doc, plot), doc.getNumber(AC_ENTITY_DOCUMENT, 'north_angle')), 'west');
    await hidePanels();
    s.selection = [];
    await settle();
    await type('north');
    await type('260,330');
    await type('180');
    expect(doc.list('north_arrow'), hasLength(1));

    // --- 9 in outer walls on centre lines 4.5 in inside the plot: their outer faces are the plot
    await type('wa');
    for (final pt in ['4.5,4.5', '235.5,4.5', '235.5,355.5', '4.5,355.5']) {
      await type(pt);
    }
    await type('close');
    expect(doc.list('wall'), hasLength(4));
    for (final w in doc.list('wall')) {
      expect(doc.getExpression(w, 'thickness'), 'wall_ext');
      expect(doc.getNumber(w, 'thickness'), closeTo(9 * inch, 1e-9));
    }
    final front = doc.list('wall').first, rear = doc.list('wall')[2];

    // --- 4.5 in inner walls: across the middle, between the bedrooms, between kitchen and toilet
    Future<int> innerWall(String a, String b) async {
      await type('wa');
      await type('i');
      await type(a);
      await type(b);
      await escape();
      final w = doc.list('wall').last;
      expect(doc.getExpression(w, 'thickness'), 'wall_int');
      expect(doc.getNumber(w, 'thickness'), closeTo(4.5 * inch, 1e-9));
      return w;
    }

    final across = await innerWall('4.5,180', '235.5,180');
    final between = await innerWall('120,4.5', '120,180');
    final toiletWall = await innerWall('170,180', '170,355.5');
    expect(doc.list('wall'), hasLength(7));

    // --- doors, each placed with a point inside its wall: the front door, one between the bedrooms, the kitchen's and the toilet's
    await type('door');
    for (final pt in ['60,6', '120,90', '60,178', '168,300']) {
      await type(pt);
    }
    await escape();
    final doors = doc.list('opening');
    expect(doors, hasLength(4));
    expect([for (final o in doors) doc.getRef(o, 'wall').id], [front, between, across, toiletWall]);

    // --- windows: one in each bedroom's side wall, the kitchen's and the toilet's rear wall
    await type('window');
    for (final pt in ['7,90', '233,90', '80,353', '200,353']) {
      await type(pt);
    }
    await escape();
    final windows = doc.list('opening').skip(4).toList();
    expect(windows, hasLength(4));
    expect([for (final o in windows) doc.getString(o, 'kind')], everyElement(contains('window')));
    expect(doc.getRef(windows[2], 'wall').id, rear);
    expect(doc.getRef(windows[3], 'wall').id, rear);

    // --- the rooms, named where they are clicked
    await type('rm');
    for (final (pt, name) in [
      ('60,90', 'Bedroom 1'),
      ('180,90', 'Bedroom 2'),
      ('80,260', 'Kitchen'),
      ('200,260', 'Toilet'),
    ]) {
      await type(pt);
      await waitFor(() => find.byKey(const Key('askText')).evaluate().isNotEmpty, 'the name of $name');
      await tester.enterText(
        find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
        name,
      );
      await tester.tap(find.byKey(const Key('askTextOk')));
      await settle();
    }
    await escape();
    expect([for (final r in doc.list('room')) doc.entityName(r)], ['Bedroom 1', 'Bedroom 2', 'Kitchen', 'Toilet']);

    // --- the areas: carpet inside the wall faces
    final carpet = {
      'Bedroom 1': 108.75 * 168.75, // x 9 to 117.75, y 9 to 177.75 (in)
      'Bedroom 2': 108.75 * 168.75, // x 122.25 to 231
      'Kitchen': 158.75 * 168.75, // x 9 to 167.75, y 182.25 to 351
      'Toilet': 58.75 * 168.75, // x 172.25 to 231
    }.map((k, v) => MapEntry(k, v * inch * inch));
    void expectAreas(AiocadDocument d, String what) {
      final info = d.planInfo();
      expect(info.spaces.where((x) => x.enclosed), hasLength(4), reason: what);
      for (final MapEntry(:key, :value) in carpet.entries) {
        final row = info.rows.singleWhere((r) => r.name == key, orElse: () => fail('$what: no row for $key'));
        expect(row.carpet, closeTo(value, 1), reason: '$what: carpet of $key');
        expect(row.builtUp, greaterThan(row.carpet), reason: '$what: built-up of $key');
      }
      // The floor's built-up area is inside the outer faces: the whole plot.
      expect(info.floorBuiltUp, closeTo(240 * 360 * inch * inch, 1), reason: what);
    }

    expectAreas(doc, 'the plan');
    await showPanels('roomsTab');
    for (final MapEntry(:key, :value) in carpet.entries) {
      final row = find.ancestor(of: find.text(key), matching: find.byType(ListTile));
      expect(row, findsOneWidget, reason: 'the schedule row of $key');
      expect(
        find.descendant(of: row, matching: find.textContaining('Carpet ${(value / sqft).toStringAsFixed(1)} ft²')),
        findsOneWidget,
        reason: 'the carpet area of $key',
      );
    }
    await hidePanels();

    Future<void> holdForScreenshot(String name) async {
      if (!screenshots) return;
      final marker = File(p.join(root.path, 'aiocad_shot'))..writeAsStringSync(name, flush: true);
      for (var i = 0; i < 200 && marker.existsSync(); i++) {
        await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
        await tester.pump();
      }
      if (marker.existsSync()) {
        marker.deleteSync();
        // ignore: avoid_print
        print('AIOCAD_SHOT $name: nobody took the screenshot');
      }
    }

    if (hasViewport) {
      vp.fitAll();
      await settle();
    }
    await holdForScreenshot('2d');

    // --- the 3D preview: beside the drawing, or in its place on a phone
    await tester.tap(find.byKey(const Key('toggle3d')));
    await settle();
    expect(find.byKey(const Key('planPreview')), findsOneWidget);
    final preview = tester.state<PlanPreviewState>(find.byType(PlanPreview)).viewport;
    if (hasViewport) {
      await waitFor(() => preview.isReady && preview.error == null, 'the 3D preview');
      await settle(10);
      await holdForScreenshot('3d');
    }
    if (find.byKey(const Key('preview-close')).evaluate().isNotEmpty) {
      await tester.tap(find.byKey(const Key('preview-close')));
    } else {
      await tester.tap(find.byKey(const Key('toggle3d')));
    }
    await settle();
    expect(find.byKey(const Key('planPreview')), findsNothing);

    // --- save
    if (mobile) {
      await tester.tap(find.byKey(const Key('save')));
      await settle();
      await tester.enterText(
        find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
        'house',
      );
      await tester.tap(find.byKey(const Key('askTextOk')));
    } else {
      dialogs.nextSavePath = p.join(root.path, 'house.aiocad');
      await tester.tap(find.byKey(const Key('save')));
    }
    await waitFor(() => !s.isDirty, 'the save');
    if (savePlanTo.isNotEmpty && s.path != null) File(s.path!).copySync(savePlanTo);

    // --- a 1:100 PDF on A3, with the room schedule
    await tester.tap(find.byKey(const Key('menu')));
    await settle();
    await tester.ensureVisible(find.byKey(const Key('menu-export')));
    await tester.tap(find.byKey(const Key('menu-export')));
    await settle();
    await tester.ensureVisible(find.byKey(const Key('menu-export-pdf'))); // it scrolls on small screens
    await tester.pump();
    await tester.tap(find.byKey(const Key('menu-export-pdf')));
    await waitFor(() => find.byKey(const Key('pdf-preview')).evaluate().isNotEmpty, 'the PDF preview');
    final pdf = tester.state<PdfExportDialogState>(find.byType(PdfExportDialog));
    await waitFor(() => pdf.preview != null && !pdf.loading, 'the PDF layout');
    expect(pdf.options.scale, 100);
    expect(pdf.options.paper, 'A3');
    expect(pdf.preview!.layout.scale, 100);
    expect(pdf.preview!.layout.table, isNotNull);
    expect(find.text('A3 · 1:100'), findsOneWidget);
    await tester.tap(find.byKey(const Key('pdf-export')));
    await waitFor(() => dialogs.exported.containsKey('house.pdf'), 'the PDF export');
    await settle();
    expect(String.fromCharCodes(dialogs.exported['house.pdf']!.take(8)), '%PDF-1.4');

    // --- an R2013 DXF: the plan as lines, hatches, text and dimensions on A- layers
    await tester.tap(find.byKey(const Key('menu')));
    await settle();
    await tester.ensureVisible(find.byKey(const Key('menu-export')));
    await tester.tap(find.byKey(const Key('menu-export')));
    await settle();
    await tester.ensureVisible(find.byKey(const Key('menu-export-dxf'))); // it scrolls on small screens
    await tester.pump();
    await tester.tap(find.byKey(const Key('menu-export-dxf')));
    await settle();
    await tester.tap(find.byKey(const Key('dxf-version-AC1027')));
    await waitFor(() => dialogs.exported.containsKey('house.dxf'), 'the DXF export');
    // A plan's export report says it was written as its drawing.
    await waitFor(() => find.text('DXF export').evaluate().isNotEmpty, 'the DXF export report');
    expect(find.text('Not written'), findsNothing);
    await tester.tap(find.text('OK'));
    await settle();
    final dxf = await AiocadDocument.importDxfBytes(app.workspace.core, dialogs.exported['house.dxf']!).result;
    addTearDown(dxf.document.dispose);
    expect(dxf.report.version, 'AC1027');
    expect(dxf.report.leftOutCount, 0);
    final layers = {for (final id in dxf.document.list('layer')) dxf.document.entityName(id)};
    expect(layers, containsAll(['A-WALL', 'A-DOOR', 'A-GLAZ', 'A-AREA-IDEN']));
    final texts = [for (final id in dxf.document.list('text')) dxf.document.getString(id, 'text')];
    for (final name in carpet.keys) {
      expect(texts.any((t) => t.contains(name)), isTrue, reason: 'the DXF labels $name: $texts');
    }
    expect(dxf.document.list('wall'), isEmpty, reason: 'other programs get plain geometry');

    // --- close; reopen from the start screen; the plan is the same
    await tester.tap(find.byKey(const Key('menu')));
    await settle(4);
    await tester.ensureVisible(find.byKey(const Key('menu-close'))); // it scrolls on small screens
    await tester.pump();
    await tester.tap(find.byKey(const Key('menu-close')));
    await settle();
    expect(app.workspace.sessions, isEmpty);
    await waitFor(() => find.text('house').evaluate().isNotEmpty, 'the recent file');
    await tester.tap(find.text('house').first);
    await waitFor(() => app.workspace.active != null, 'the reopened document');
    s = app.workspace.active!;
    expect(s.units, 'ft-in');
    expect(s.document.list('wall'), hasLength(7));
    expect(s.document.list('opening'), hasLength(8));
    expect(s.document.getNumber(AC_ENTITY_DOCUMENT, 'north_angle'), closeTo(180, 1e-9));
    expectAreas(s.document, 'the reopened plan');

    // ignore: avoid_print
    print(
      'AIOCAD_M3 plan flow passed (${mobile ? 'app storage' : 'file dialogs'}, '
      '${hasViewport ? 'with' : 'no'} viewport)',
    );
    await tester.pumpWidget(const SizedBox());
  });
}
