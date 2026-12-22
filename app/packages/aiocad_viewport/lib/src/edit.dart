// SPDX-License-Identifier: GPL-3.0-or-later
// 2D edits (M2): transforms, trim, extend, offset and fillet. Each is one undo step, or part of
// the open transaction.
import 'dart:ffi';
import 'dart:math' as math;

import 'package:ffi/ffi.dart';

import 'document.dart';

/// A 2D affine map x' = a·x + b·y + tx, y' = c·x + d·y + ty.
final class Affine2 {
  const Affine2(this.a, this.b, this.c, this.d, this.tx, this.ty);
  static const identity = Affine2(1, 0, 0, 1, 0, 0);
  final double a, b, c, d, tx, ty;

  factory Affine2.translate(Point2 v) => Affine2(1, 0, 0, 1, v.x, v.y);
  factory Affine2.rotate(double radians, [Point2 about = Point2.zero]) {
    final co = math.cos(radians), si = math.sin(radians);
    return Affine2(co, -si, si, co, about.x - co * about.x + si * about.y, about.y - si * about.x - co * about.y);
  }
  factory Affine2.scale(double s, [Point2 about = Point2.zero]) =>
      Affine2(s, 0, 0, s, about.x - s * about.x, about.y - s * about.y);

  /// Reflection about the line through p and q.
  factory Affine2.mirror(Point2 p, Point2 q) {
    final dx = q.x - p.x, dy = q.y - p.y;
    final l2 = dx * dx + dy * dy;
    if (l2 == 0) throw ArgumentError('the mirror line needs two different points');
    final a = (dx * dx - dy * dy) / l2, b = 2 * dx * dy / l2;
    // x' = R(x - p) + p with R = [[a, b], [b, -a]]
    return Affine2(a, b, b, -a, p.x - a * p.x - b * p.y, p.y - b * p.x + a * p.y);
  }

  Point2 apply(Point2 p) => Point2(a * p.x + b * p.y + tx, c * p.x + d * p.y + ty);

  /// This, then [next].
  Affine2 then(Affine2 n) => Affine2(
        n.a * a + n.b * c,
        n.a * b + n.b * d,
        n.c * a + n.d * c,
        n.c * b + n.d * d,
        n.a * tx + n.b * ty + n.tx,
        n.c * tx + n.d * ty + n.ty,
      );
}

extension DrawingEdits on AiocadDocument {
  /// Moves, rotates, scales or mirrors [ids] (or copies of them). Returns the resulting ids.
  List<int> transform(List<int> ids, Affine2 m, {bool copy = false, String? label}) => using((arena) {
        final cIds = _ids(arena, ids);
        final out = arena<Uint64>(ids.isEmpty ? 1 : ids.length);
        final count = arena<Size>();
        final cLabel = label == null ? nullptr : label.toNativeUtf8(allocator: arena).cast<Char>();
        core.check(core.raw.ac_edit_transform(
            handle, cIds, ids.length, m.a, m.b, m.c, m.d, m.tx, m.ty, copy ? 1 : 0, cLabel, out, ids.length, count));
        return List<int>.generate(count.value, (i) => out[i]);
      });

  List<int> move(List<int> ids, Point2 by, {bool copy = false}) =>
      transform(ids, Affine2.translate(by), copy: copy, label: copy ? 'Copy' : 'Move');
  List<int> rotate(List<int> ids, double radians, Point2 about, {bool copy = false}) =>
      transform(ids, Affine2.rotate(radians, about), copy: copy, label: 'Rotate');
  List<int> scale(List<int> ids, double factor, Point2 about, {bool copy = false}) =>
      transform(ids, Affine2.scale(factor, about), copy: copy, label: 'Scale');
  List<int> mirror(List<int> ids, Point2 p, Point2 q, {bool copy = true}) =>
      transform(ids, Affine2.mirror(p, q), copy: copy, label: 'Mirror');

  /// Cuts away the piece of [target] under [pick]. [cutters] empty: every visible drawing.
  /// Returns what remains (empty if the whole entity went).
  List<int> trim(int target, Point2 pick, {List<int> cutters = const []}) => using((arena) {
        const capacity = 4; // a trim leaves at most two pieces
        final out = arena<Uint64>(capacity);
        final count = arena<Size>();
        core.check(core.raw.ac_edit_trim(handle, target, _ids(arena, cutters), cutters.length, pick.x, pick.y,
            out, capacity, count));
        return List<int>.generate(math.min(count.value, capacity), (i) => out[i]);
      });

  /// Lengthens the end of [target] nearest [pick] to the first boundary. False if none in reach.
  bool extend(int target, Point2 pick, {List<int> boundaries = const []}) => using((arena) {
        final out = arena<Int32>();
        core.check(core.raw.ac_edit_extend(
            handle, target, _ids(arena, boundaries), boundaries.length, pick.x, pick.y, out));
        return out.value != 0;
      });

  /// A new entity offset from [source] by [distance] towards [side].
  int offset(int source, double distance, Point2 side) => using((arena) {
        final out = arena<Uint64>();
        core.check(core.raw.ac_edit_offset(handle, source, distance, side.x, side.y, out));
        return out.value;
      });

  /// Fillets two lines, arcs or circles. Returns the new arc (0 for radius 0).
  int fillet(int a, Point2 pickA, int b, Point2 pickB, double radius) => using((arena) {
        final out = arena<Uint64>();
        core.check(core.raw.ac_edit_fillet(handle, a, pickA.x, pickA.y, b, pickB.x, pickB.y, radius, out));
        return out.value;
      });
}

Pointer<Uint64> _ids(Arena arena, List<int> ids) {
  if (ids.isEmpty) return nullptr;
  final p = arena<Uint64>(ids.length);
  for (var i = 0; i < ids.length; i++) {
    p[i] = ids[i];
  }
  return p;
}
