// SPDX-License-Identifier: GPL-3.0-or-later
// The M6 sheet flow on every platform: a box and a hole through it on a sheet with its usual views;
// a view picked, dragged and scaled, others in line with it following; a section along a line; the
// part changed, and the sheet with it; saved, opened again and exported. Where the platform has no
// viewport, views are picked by id.
//
//   xvfb-run -a flutter test integration_test/sheet_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/sheet_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
import 'dart:io';

import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart' hide Flow;
import 'package:path/path.dart' as p;

import 'part_flow_test.dart' show Flow, screenshots;

/// What the flow does on a sheet.
extension SheetFlow on Flow {
  DraftController get draft => tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;

  Offset onScreen(Point2 paper) =>
      tester.getTopLeft(find.byType(AiocadViewport)) + vp.view2d.value.worldToScreen(paper);

  Point2 middle(int view) {
    final a = doc.viewArea(view);
    return (a.min + a.max) * 0.5;
  }

  /// The sheet is drawn and framed, with this view on it.
  Future<void> drawn(int view) async {
    if (!hasViewport) return;
    final at = middle(view);
    await waitFor(() => vp.viewAt(at) == view, 'the view on the sheet');
    await settle(8);
  }

  Future<void> click(Point2 paper) async {
    await tester.tapAt(onScreen(paper), kind: PointerDeviceKind.mouse);
    await settle();
  }

  Future<void> selectView(int view) async {
    if (!hasViewport) {
      s.selected = view;
      return settle();
    }
    await drawn(view);
    await click(middle(view));
    expect(s.selected, view);
  }

  Future<void> hold(String name) async {
    if (!screenshots) return;
    final marker = File(p.join(root.path, 'aiocad_shot'))..writeAsStringSync(name, flush: true);
    for (var i = 0; i < 200 && marker.existsSync(); i++) {
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
      await tester.pump();
    }
    if (marker.existsSync()) marker.deleteSync();
  }
}

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a sheet of a part: its views, a section, and the part changed', (tester) async {
    final f = await Flow.start(tester);
    final doc = f.doc, s = f.s;

    // --- a box with a hole through its top
    await f.tap('addBox');
    await f.waitFor(() => s.bodies.isNotEmpty && !doc.partBusy, 'the box');
    final body = s.bodies.single;
    final extrude = doc.steps.last;
    s.edit('Hole', () {
      final sketch = doc.createEntity('sketch');
      final circle = doc.createEntity('circle');
      doc
        ..setRef(circle, 'owner', EntityRef(sketch))
        ..setPoint(circle, 'centre', const Point2(60, 40))
        ..setNumber(circle, 'radius', 15);
      final cut = doc.createEntity('extrude');
      doc
        ..setRef(cut, 'sketch', EntityRef(sketch))
        ..setRef(cut, 'body', EntityRef(body))
        ..setString(cut, 'result', 'cut')
        ..setNumber(cut, 'length', 100)
        ..setBool(sketch, 'visible', false);
    });
    await f.built();
    expect(doc.partState.steps.every((e) => e.status == StepStatus.built), isTrue);

    // --- a sheet with its usual views
    if (f.phone) {
      await f.tap('menu');
      await f.tap('menu-new-sheet');
    } else {
      await f.tap('newSheet');
    }
    await tester.tap(find.byKey(const Key('sheetCreate')));
    await f.waitFor(() => s.sheet != 0, 'the sheet');
    final [front, side, top, iso] = s.here('view');
    await f.drawn(front);
    for (final v in [side, top, iso]) {
      await f.drawn(v);
    }
    await f.hold('sheet');

    // --- dimensions: the length of an edge, across the hole, between the hole and a side
    final dims = <int>[];
    if (f.hasViewport) {
      final area = doc.viewArea(top), scale = doc.getNumber(top, 'scale');
      final hole = f.middle(top), r = 15 / scale;
      Future<int> dimension(String command, List<Point2> clicks) async {
        f.draft.submit(command);
        final seen = <String>[];
        for (final c in clicks) {
          final v = f.vp.view2d.value, there = f.vp.sheetShapeAt(c, 1);
          await f.click(c);
          seen.add('$c -> ${f.draft.cursor}, ${there?.ref}, ${v.mmPerPixel} mm/px, ${f.draft.snap?.kind}');
        }
        expect(f.draft.tool, isNull, reason: '$command: ${f.draft.message}\n${seen.join('\n')}');
        final id = doc.list('dimension').last;
        expect(doc.getRef(id, 'view').id, top);
        dims.add(id);
        return id;
      }

      final length = await dimension('dli', [Point2(hole.x + 20, area.min.y), Point2(hole.x + 20, area.min.y - 8)]);
      expect(doc.getShapes(length, 'shapes').single.kind, 'edge');
      expect(doc.dimensionText(length).value, closeTo(120, 1e-9));
      final across = await dimension('ddi', [hole + Point2(r * 0.6, r * 0.8), hole + Point2(r + 6, r + 6)]);
      expect(doc.dimensionText(across).value, closeTo(30, 1e-9));
      final aside = await dimension('dal', [
        hole + Point2(-r, 0),
        Point2(area.min.x, hole.y + 10),
        Point2(hole.x - 10, area.max.y + 6),
      ]);
      expect(doc.getShapes(aside, 'shapes'), hasLength(2));
      expect(doc.dimensionText(aside).value, closeTo(60, 1e-9));
      // Lengths can't be read off a slanted view.
      f.draft.submit('dal');
      final corner = doc.viewArea(iso);
      await f.click(Point2(corner.min.x, (corner.min.y + corner.max.y) / 2));
      expect(f.draft.message, contains('front, side or top'));
      f.draft.escape();
      await f.settle();

      f.draft.submit('cm');
      await f.click(hole + Point2(r, 0));
      f.draft.submit('');
      expect(doc.list('centre_mark'), hasLength(1));
      f.draft.submit('dor');
      await f.click(area.min);
      await f.click(hole);
      await f.click(Point2(hole.x, area.max.y + 14));
      f.draft.submit('');
      expect(doc.dimensionText(doc.list('dimension').last).value, closeTo(60, 1e-9));
      await f.hold('dimensions');
      s.selected = front;
      f.draft.submit('vd');
      await f.settle();
      expect([for (final d in doc.list('dimension')) doc.getRef(d, 'view').id].where((v) => v == front), hasLength(2));
    }

    // --- a view picked and dragged by its grip: the one beside it stays in line
    await f.selectView(front);
    final from = f.middle(front), to = from + const Point2(5, -10);
    if (f.hasViewport) {
      // On a phone's small sheet the way is shorter than it snaps.
      f.draft.toggle(osnap: false);
      final drag = await tester.startGesture(f.onScreen(from), kind: PointerDeviceKind.mouse);
      await tester.pump(const Duration(milliseconds: 50));
      await drag.moveTo(f.onScreen(from + const Point2(3, -4)));
      await tester.pump(const Duration(milliseconds: 50));
      await drag.moveTo(f.onScreen(to));
      await tester.pump(const Duration(milliseconds: 50));
      await drag.up();
      await f.settle();
      final moved = f.middle(front);
      f.draft.toggle(osnap: true);
      expect((moved.x - to.x).abs() + (moved.y - to.y).abs(), lessThan(1));
    }
    expect(f.middle(side).y, closeTo(f.middle(front).y, 1e-6));
    expect(f.middle(top).x, closeTo(f.middle(front).x, 1e-6));

    // --- cut through the hole, along an upright line over the front view
    for (final v in [side, iso]) {
      s.edit('Make room', () => doc.removeEntity(v));
    }
    s.selected = front;
    await f.settle();
    f.draft.submit('vs');
    final a = doc.viewArea(front), mid = f.middle(front);
    f.draft
      ..submit('${mid.x},${a.max.y + 5}')
      ..submit('${mid.x},${a.min.y - 5}')
      ..submit('${mid.x + 160},${mid.y}');
    await f.settle();
    final section = s.selected!;
    expect(s.nameOf(section), 'Section A-A');
    expect(doc.getNumber(section, 'cut_at').abs(), closeTo(60, 1e-6));
    await f.drawn(section);
    await f.hold('section');

    // --- the part changes, and what the sheet shows with it
    s.edit('Higher', () => doc.setNumber(extrude, 'length', 60));
    await f.built();
    await f.settle();
    if (dims.isNotEmpty) {
      s.edit('Wider', () => doc.setNumber(doc.list('circle').single, 'radius', 20));
      await f.built();
      await f.settle();
      expect(doc.dimensionText(dims[1]).value, closeTo(40, 1e-9));
      expect(doc.partState.lost, isEmpty);
      // Without the hole, what measured it says so and stays.
      s.edit('No hole', () => doc.setBool(doc.steps.last, 'suppressed', true));
      await f.built();
      await f.settle();
      expect(doc.partState.lost, contains(dims[1]));
      expect(doc.partState.lost, contains(dims[2]));
      expect(doc.partState.lost, isNot(contains(dims[0])));
      s.selected = dims[2];
      await f.settle();
      await f.hold('lost');
      s.undo();
      await f.built();
      await f.settle();
      expect(doc.partState.lost, isEmpty);
    }
    final taller = doc.viewArea(front);
    expect(taller.max.y - taller.min.y, closeTo(60 / doc.getNumber(front, 'scale'), 1e-3));
    if (f.hasViewport) {
      final edge = Point2(f.middle(front).x + 20, taller.max.y);
      await f.waitFor(() => f.vp.sheetShapeAt(edge, 1)?.ref.kind == 'edge', 'the new top edge');
    }

    // --- saved
    final path = p.join(f.root.path, 'bracket.aiocad');
    await tester.runAsync(() => f.app.workspace.save(s, 'Saving', path: path));
    await f.settle();
    expect(doc.isDirty, isFalse);

    // --- exported: a PDF page, and a layout in a DXF file
    await f.tap('menu');
    await f.tap('menu-export');
    await f.tap('menu-export-pdf');
    await tester.tap(find.byKey(const Key('pdf-export')));
    await f.waitFor(() => f.dialogs.exported.containsKey('bracket.pdf'), 'the PDF');
    final pdf = String.fromCharCodes(f.dialogs.exported['bracket.pdf']!);
    expect(pdf, startsWith('%PDF-1.4'));
    expect(RegExp(r'/Type /Page\b').allMatches(pdf), hasLength(1));
    await f.settle();
    await f.tap('menu');
    await f.tap('menu-export');
    await f.tap('menu-export-dxf');
    await tester.tap(find.byKey(const Key('dxf-version-AC1027')));
    await f.waitFor(() => f.dialogs.exported.containsKey('bracket.dxf'), 'the DXF');
    await f.waitFor(() => find.byType(AlertDialog).evaluate().isNotEmpty, 'the report');
    expect(find.textContaining('1 sheet was written as a layout'), findsOneWidget);
    await f.hold('exported');
    Navigator.of(tester.element(find.byType(AlertDialog))).pop();
    await f.settle();
    final dxf = String.fromCharCodes(f.dialogs.exported['bracket.dxf']!);
    expect('AcDbLayout'.allMatches(dxf), hasLength(2)); // of the model, and the sheet
    expect(s.sheet, isNot(0));

    // --- closed and opened again, the sheet shows the same
    final sheet = s.sheet;
    final areas = {for (final v in doc.list('view')) v: doc.viewArea(v)};
    final texts = {for (final d in doc.list('dimension')) d: doc.dimensionText(d).text};
    await f.app.workspace.close(s);
    await f.app.workspace.openPath(path, lookupAppLocalizations(const Locale('en')));
    await f.waitFor(() => !f.doc.partBusy && f.doc.partState.bodies.isNotEmpty, 'the part from the file');
    await f.waitFor(() => find.byType(SnackBar).evaluate().isEmpty, 'the message to go'); // it covers the sheets on phones
    if (f.phone) await f.tap('sheetList');
    await f.tap('sheetTab-$sheet');
    expect(f.s.sheet, sheet);
    await f.drawn(section);
    for (final MapEntry(key: view, value: was) in areas.entries) {
      final now = f.doc.viewArea(view);
      for (final (a, b) in [(now.min, was.min), (now.max, was.max)]) {
        expect(a.x, closeTo(b.x, 1e-6));
        expect(a.y, closeTo(b.y, 1e-6));
      }
    }
    expect({for (final d in f.doc.list('dimension')) d: f.doc.dimensionText(d).text}, texts);
    expect(f.doc.partState.lost, isEmpty);
    await f.hold('reopened');

    // --- back to the part
    if (f.phone) await f.tap('sheetList');
    await f.tap('sheetTab-0');
    expect(f.s.sheet, 0);
    await f.waitFor(() => find.byKey(const Key('addBox')).evaluate().isNotEmpty, 'the part');
  });
}
