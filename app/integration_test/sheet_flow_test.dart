// SPDX-License-Identifier: GPL-3.0-or-later
// The M6 sheet flow on every platform: a box and a hole through it on a sheet with its usual views;
// a view picked, dragged and scaled, others in line with it following; a section along a line; the
// part changed, and the sheet with it. Where the platform has no viewport, views are picked by id.
//
//   xvfb-run -a flutter test integration_test/sheet_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/sheet_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
import 'dart:io';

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

    // --- a view picked and dragged by its grip: the one beside it stays in line
    await f.selectView(front);
    final from = f.middle(front), to = from + const Point2(5, -10);
    if (f.hasViewport) {
      final drag = await tester.startGesture(f.onScreen(from), kind: PointerDeviceKind.mouse);
      await tester.pump(const Duration(milliseconds: 50));
      await drag.moveTo(f.onScreen(from + const Point2(3, -4)));
      await tester.pump(const Duration(milliseconds: 50));
      await drag.moveTo(f.onScreen(to));
      await tester.pump(const Duration(milliseconds: 50));
      await drag.up();
      await f.settle();
      final moved = f.middle(front);
      // It snaps to points nearby.
      expect((moved.x - to.x).abs() + (moved.y - to.y).abs(), lessThan(8));
      expect(moved.y, lessThan(from.y - 3));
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
    final taller = doc.viewArea(front);
    expect(taller.max.y - taller.min.y, closeTo(60 / doc.getNumber(front, 'scale'), 1e-3));
    if (f.hasViewport) {
      final edge = Point2(f.middle(front).x + 20, taller.max.y);
      await f.waitFor(() => f.vp.sheetShapeAt(edge, 1)?.ref.kind == 'edge', 'the new top edge');
    }

    // --- back to the part
    if (f.phone) await f.tap('sheetList');
    await f.tap('sheetTab-0');
    expect(s.sheet, 0);
    await f.waitFor(() => find.byKey(const Key('addBox')).evaluate().isNotEmpty, 'the part');
  });
}
