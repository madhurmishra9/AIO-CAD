// SPDX-License-Identifier: GPL-3.0-or-later
// The M2 Draft flow on every platform: a 20 ft × 30 ft plot outline from typed points, offset
// 9 in inward for the walls (picked with a tap), a line snapped to the inner corner, a linear
// dimension, undo/redo, save, close, reopen (with its thumbnail), export as DXF, import that
// DXF and compare. Where the platform has no viewport (the Windows runner, the iOS Simulator),
// the pick and the snap can't be tapped: the offset picks through the tool and the line's start
// is typed, and the log says so.
//
//   xvfb-run -a flutter test integration_test/draft_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/draft_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/draft_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';
import 'dart:math' as math;

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/modify_tools.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../test/support.dart';

/// --dart-define=AIOCAD_TEST_PHONE=true runs the phone variant on a desktop.
const testPhone = bool.fromEnvironment('AIOCAD_TEST_PHONE');

/// --dart-define=AIOCAD_EXPECT_NO_VIEWPORT=true: the platform has no viewport (KNOWN_GAPS G13, G25).
const expectNoViewport = bool.fromEnvironment('AIOCAD_EXPECT_NO_VIEWPORT');

const ft = 304.8;

double dist(Point2 a, Point2 b) => math.sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
const wall = 228.6; // 9 in

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('draw, offset, snap, dimension, save, reopen, DXF round trip', (tester) async {
    expect(AiocadCore.instance, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    final mobile = testPhone || Platform.isAndroid || Platform.isIOS;
    if (testPhone) {
      tester.view.physicalSize = const Size(390, 844) * tester.view.devicePixelRatio;
      addTearDown(tester.view.resetPhysicalSize);
    }
    final root = Directory.systemTemp.createTempSync('aiocad_draft_flow');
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
    await tester.tap(find.text('Draft'));
    await settle();
    var s = app.workspace.active!;
    final view = tester.widget<DraftViewport>(find.byType(DraftViewport));
    final d = view.draft, vp = view.viewport;
    if (find.byKey(const Key('commandField')).evaluate().isEmpty) {
      await tester.tap(find.byKey(const Key('keyboardToggle'))); // phones: the command line on demand
      await settle();
    }

    Future<void> type(String text) async {
      final field = find.byKey(const Key('commandField'));
      // On phones a tap on the drawing takes the keyboard away; the user taps the field again.
      // (enterText alone wouldn't refocus a field it focused before.)
      final editable = tester.state<EditableTextState>(find.descendant(of: field, matching: find.byType(EditableText)));
      if (!editable.widget.focusNode.hasFocus) {
        await tester.tap(field);
        await settle(2);
      }
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(3);
    }

    // A mouse click places a point exactly where it lands (touch aims above the finger).
    Future<void> click(Point2 world, [Offset nudge = Offset.zero]) async {
      final at = tester.getTopLeft(find.byType(DraftViewport)) + vp.view2d.value.worldToScreen(world) + nudge;
      await tester.tapAt(at, kind: PointerDeviceKind.mouse);
      await settle(3);
    }

    List<Point2> vertices(AiocadDocument doc, int id) => [for (final v in doc.getPoints(id, 'vertices')) v.point];

    void expectNear(Point2 a, Point2 b, String what) {
      expect(dist(a, b), lessThan(1e-6), reason: '$what: $a, expected $b');
    }

    // --- an expression error: the core throws inside the C ABI, which returns it as an error
    // (this aborted the Linux app until the runner put libc++abi first; see the plugin's CMake)
    await type('c');
    await type('@x,1');
    expect(
      tester.widget<TextField>(find.byKey(const Key('commandField'))).controller?.text,
      '@x,1',
      reason: 'a bad expression stays in the field',
    );
    expect(d.message, contains("'x'"), reason: "the core's error is shown");
    expect(s.document.list('circle'), isEmpty);
    d.escape();
    await settle(2);

    // --- the plot outline, from typed points
    await type('rec');
    await type('0,0');
    await type('@${20 * ft},${30 * ft}');
    final outer = s.document.list('polyline').single;
    expect(s.document.getBool(outer, 'closed'), isTrue);

    // Frame it once the engine has drawn it; the viewport needs a GPU.
    final hasViewport = vp.isReady && vp.error == null;
    if (expectNoViewport) expect(hasViewport, isFalse, reason: 'this platform was expected to have no viewport');
    if (hasViewport) {
      await waitFor(() {
        vp.fitAll();
        final v = vp.view2d.value;
        return (v.worldToScreen(Point2(20 * ft, 30 * ft)) - v.worldToScreen(const Point2(0, 0))).distance > 100;
      }, 'the outline in view');
    }

    // --- offset 9 in inward: pick the bottom edge, then the side
    await type('o');
    await type('$wall');
    if (hasViewport) {
      await waitFor(
        () => vp.pickAt(vp.view2d.value.worldToScreen(Point2(10 * ft, 0))) == outer,
        'the outline under the cursor',
      );
      await click(Point2(10 * ft, 0));
    } else {
      (d.tool as OffsetTool).pickEntity(outer, Point2(10 * ft, 0));
    }
    expect(d.tool!.picksEntity, isFalse, reason: 'the offset should have picked the outline');
    await type('${10 * ft},${15 * ft}'); // the side: inside
    await type(''); // Enter ends Offset
    final inner = s.document.list('polyline').firstWhere((id) => id != outer);
    final corner = const Point2(wall, wall);
    final innerPts = vertices(s.document, inner);
    expect(innerPts, hasLength(4));
    for (final want in [
      corner,
      Point2(20 * ft - wall, wall),
      Point2(20 * ft - wall, 30 * ft - wall),
      Point2(wall, 30 * ft - wall),
    ]) {
      expect(innerPts.any((q) => dist(q, want) < 1e-6), isTrue, reason: 'inner outline lacks $want: $innerPts');
    }

    // --- a line from the inner corner: snapped with a click a few pixels off it
    await type('l');
    if (hasViewport) {
      vp.zoomAt(0.25, vp.view2d.value.worldToScreen(corner)); // the outer corner well outside the aperture
      await settle();
      await waitFor(() {
        d.hover(vp.view2d.value.worldToScreen(corner) + const Offset(3, 2));
        return d.snap?.kind == SnapKind.endpoint;
      }, 'the endpoint snap');
      await click(corner, const Offset(3, 2));
    } else {
      await type('$wall,$wall');
    }
    await type('@${-4 * ft},0');
    await type(''); // Enter ends Line
    final line = s.document.list('line').single;
    // A snap gives the inner outline's own vertex, bit for bit; a typed start is within rounding.
    final innerCorner = innerPts.firstWhere((q) => dist(q, corner) < 1e-6);
    if (hasViewport) {
      expect(s.document.getPoint(line, 'start'), innerCorner, reason: 'the snap should give the vertex exactly');
    } else {
      expectNear(s.document.getPoint(line, 'start'), innerCorner, 'line start');
    }

    // --- a linear dimension along the bottom
    await type('dli');
    await type('0,0');
    await type('${20 * ft},0');
    await type('${10 * ft},${-3 * ft}');
    final dim = s.document.list('dimension').single;
    expect(s.document.dimensionText(dim).text, '6096');

    // --- undo and redo
    await tester.tap(find.byKey(const Key('undo')));
    await settle();
    expect(s.document.list('dimension'), isEmpty);
    await tester.tap(find.byKey(const Key('redo')));
    await settle();
    expect(s.document.list('dimension'), hasLength(1));

    // --- save
    if (mobile) {
      await tester.tap(find.byKey(const Key('save')));
      await settle();
      await tester.enterText(
        find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
        'plot',
      );
      await tester.tap(find.byKey(const Key('askTextOk')));
    } else {
      dialogs.nextSavePath = p.join(root.path, 'plot.aiocad');
      await tester.tap(find.byKey(const Key('save')));
    }
    await waitFor(() => !s.isDirty, 'the save');

    // --- export as DXF (R2013)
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
    await waitFor(() => dialogs.exported.containsKey('plot.dxf'), 'the DXF export');
    await settle();

    // --- close; the start screen shows the file with its thumbnail; reopen
    await tester.tap(find.byKey(const Key('menu')));
    await settle(4);
    await tester.ensureVisible(find.byKey(const Key('menu-close'))); // it scrolls on small screens
    await tester.pump();
    await tester.tap(find.byKey(const Key('menu-close')));
    await settle();
    expect(app.workspace.sessions, isEmpty);
    await waitFor(() => find.byType(Image).evaluate().isNotEmpty, 'the thumbnail');
    await tester.tap(find.text('plot').first);
    await waitFor(() => app.workspace.active != null, 'the reopened document');
    s = app.workspace.active!;

    // --- the reopened document and the imported DXF both hold the drawing
    final imported = (await AiocadDocument.importDxfBytes(app.workspace.core, dialogs.exported['plot.dxf']!).result);
    addTearDown(imported.document.dispose);
    for (final (doc, what) in [(s.document, 'reopened'), (imported.document, 'DXF')]) {
      expect(doc.list('polyline'), hasLength(2), reason: what);
      expect(doc.list('line'), hasLength(1), reason: what);
      expect(doc.list('dimension'), hasLength(1), reason: what);
      expectNear(doc.getPoint(doc.list('line').single, 'start'), corner, '$what line start');
      expect(doc.dimensionText(doc.list('dimension').single).text, '6096', reason: what);
      final outlines = [for (final id in doc.list('polyline')) vertices(doc, id)];
      final areas = outlines.map((pts) {
        var a = 0.0;
        for (var i = 0; i < pts.length; i++) {
          final q = pts[(i + 1) % pts.length];
          a += pts[i].x * q.y - q.x * pts[i].y;
        }
        return (a / 2).abs();
      }).toList()..sort();
      expect(areas[0], closeTo((20 * ft - 2 * wall) * (30 * ft - 2 * wall), 1e-3), reason: '$what inner area');
      expect(areas[1], closeTo(20 * ft * 30 * ft, 1e-3), reason: '$what outer area');
    }
    expect(imported.report.leftOutCount, 0);

    // ignore: avoid_print
    print(
      'AIOCAD_M2 draft flow passed (${mobile ? 'app storage' : 'file dialogs'}, '
      '${hasViewport ? 'pick and snap by tapping' : 'no viewport: pick and snap through the tool'})',
    );
    await tester.pumpWidget(const SizedBox());
  });
}
