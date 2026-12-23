// SPDX-License-Identifier: GPL-3.0-or-later
// Draft mode's plan view: the Dart View2D maths, and the same maths in the engine through an
// offscreen viewport. The engine part needs a built core with rendering (lavapipe is enough):
//   AIOCAD_CORE_LIB=$PWD/../../../build/core/libaiocad_core.so flutter test test/view2d_test.dart
import 'dart:ffi';
import 'dart:io';

import 'package:ffi/ffi.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:aiocad_viewport/src/aiocad_core_bindings.g.dart';

void main() {
  const v = View2D(cx: 1000, cy: -50, mmPerPixel: 0.5, width: 800, height: 600, pixelRatio: 2, active: true);

  test('world and screen round trip', () {
    expect(v.worldToScreen(const Point2(1000, -50)), const Offset(200, 150)); // the centre
    expect(v.worldToScreen(const Point2(1001, -50)).dx, 201); // 1 mm = 1 logical px here
    expect(v.worldToScreen(const Point2(1000, -49)).dy, 149); // y up in the world, down on screen
    for (final o in [Offset.zero, const Offset(17.25, 301.5), const Offset(400, 300)]) {
      final back = v.worldToScreen(v.screenToWorld(o));
      expect((back - o).distance, lessThan(1e-9));
    }
    expect(v.mmPerLogicalPixel, 1);
    final vis = v.visible;
    expect(vis.min, const Point2(800, -200));
    expect(vis.max, const Point2(1200, 100));
  });

  test('pan and zoom keep the pointer on its point', () {
    const focal = Offset(50, 80);
    final under = v.screenToWorld(focal);
    final z = v.zoomedAt(0.25, focal);
    expect(z.mmPerPixel, 0.125);
    expect((z.worldToScreen(under) - focal).distance, lessThan(1e-9));
    final p = v.panned(const Offset(10, -5));
    // The drawing moves with the drag.
    expect((p.worldToScreen(const Point2(1000, -50)) - const Offset(210, 145)).distance, lessThan(1e-9));
  });

  final libPath = Platform.environment['AIOCAD_CORE_LIB'];
  group('engine plan view', () {
    late AiocadCore core;
    setUpAll(() => core = AiocadCore.openAt(libPath!));

    test('pick, select and zoom agree with View2D', () {
      final raw = core.raw;
      final doc = AiocadDocument.create(core);
      final ids = doc.edit('Draw', () {
        final a = doc.createEntity('line');
        doc.setPoint(a, 'start', const Point2(0, 0));
        doc.setPoint(a, 'end', const Point2(100, 0));
        final c = doc.createEntity('circle');
        doc.setPoint(c, 'centre', const Point2(50, 50));
        doc.setNumber(c, 'radius', 10);
        return [a, c];
      });
      using((arena) {
        final desc = arena<ac_viewport_desc>();
        desc.ref.width = 320;
        desc.ref.height = 240;
        final out = arena<Pointer<ac_viewport>>();
        final rc = raw.ac_viewport_create(desc, out);
        if (rc != AC_OK) {
          markTestSkipped('no viewport: ${core.lastError}');
          return;
        }
        final vp = out.value;
        try {
          core.check(raw.ac_viewport_set_mode_2d(vp, 1));
          core.check(raw.ac_viewport_set_document(vp, doc.handle));
          core.check(raw.ac_viewport_wait_idle(vp, 20000));
          core.check(raw.ac_viewport_fit_all(vp));
          core.check(raw.ac_viewport_wait_idle(vp, 20000));
          final view = arena<ac_view_2d>();
          core.check(raw.ac_viewport_get_view_2d(vp, view));
          var dv = View2D.fromNative(view.ref, 1);
          expect(dv.active, isTrue);
          expect(dv.width, 320);
          // Framed: everything (0..100 × 0..60) is on screen.
          final vis = dv.visible;
          expect(vis.min.x, lessThanOrEqualTo(0));
          expect(vis.max.y, greaterThanOrEqualTo(60));

          final id = arena<Uint64>();
          core.check(raw.ac_viewport_pick(vp, 50, 0.2, 1, id));
          expect(id.value, ids[0]);
          final n = arena<Size>();
          final found = arena<Uint64>(4);
          core.check(raw.ac_viewport_pick_box(vp, 30, 30, 70, 70, 0, found, 4, n));
          expect(n.value, 1);
          expect(found[0], ids[1]);
          core.check(raw.ac_viewport_set_selection(vp, found, 1));

          // Snaps: the line's end, the circle's quadrant; nothing but the cursor far away.
          final sn = arena<ac_snap>();
          core.check(raw.ac_viewport_snap(vp, 99, 1, 3, SnapKind.mask(SnapKind.defaults), 0, 0, 0, 10, sn));
          expect(SnapKind.fromBit(sn.ref.kind), SnapKind.endpoint);
          expect(sn.ref.x, 100);
          expect(sn.ref.id, ids[0]);
          core.check(raw.ac_viewport_snap(vp, 61, 49, 3, SnapKind.mask(SnapKind.defaults), 0, 0, 0, 10, sn));
          expect(SnapKind.fromBit(sn.ref.kind), SnapKind.quadrant);
          core.check(raw.ac_viewport_snap(vp, 500, 500, 3, SnapKind.grid.bit, 0, 0, 0, 25, sn));
          expect(SnapKind.fromBit(sn.ref.kind), SnapKind.grid);
          expect(sn.ref.x, 500);
          core.check(raw.ac_viewport_set_hover(vp, ids[0]));

          // The engine zooms exactly as View2D predicts.
          const focal = Offset(40, 200);
          final predicted = dv.zoomedAt(0.5, focal).panned(const Offset(12, -7));
          core.check(raw.ac_viewport_zoom_at(vp, 0.5, focal.dx, focal.dy));
          core.check(raw.ac_viewport_pan(vp, 12, -7));
          core.check(raw.ac_viewport_wait_idle(vp, 20000));
          core.check(raw.ac_viewport_get_view_2d(vp, view));
          dv = View2D.fromNative(view.ref, 1);
          expect(dv.sameCamera(predicted), isTrue, reason: '$dv vs $predicted');
          expect(dv.seq, isNot(0));
        } finally {
          raw.ac_viewport_destroy(vp);
        }
      });
      doc.dispose();
    });
  }, skip: libPath == null ? 'AIOCAD_CORE_LIB not set' : false);
}
