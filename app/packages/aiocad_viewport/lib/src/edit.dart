// SPDX-License-Identifier: GPL-3.0-or-later
// 2D edits (M2): transforms, trim, extend, offset and fillet; hatches (M3). Each is one undo
// step, or part of the open transaction.
import 'dart:ffi';
import 'dart:math' as math;

import 'package:ffi/ffi.dart';

import 'core.dart';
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

  /// Rounds all sharp corners of a polyline: how many, and how many the radius is too large for.
  ({int rounded, int left}) filletAll(int polyline, double radius) => using((arena) {
        final rounded = arena<Size>(), left = arena<Size>();
        core.check(core.raw.ac_edit_fillet_all(handle, polyline, radius, rounded, left));
        return (rounded: rounded.value, left: left.value);
      });

  /// Cuts the corner of two lines, [da] from it on [a] and [db] on [b]; with one polyline twice, the
  /// corner between two of its sides. Returns the new line's id, or 0 if there is none.
  int chamfer(int a, Point2 pickA, int b, Point2 pickB, double da, double db) => using((arena) {
        final out = arena<Uint64>();
        core.check(core.raw.ac_edit_chamfer(handle, a, pickA.x, pickA.y, b, pickB.x, pickB.y, da, db, out));
        return out.value;
      });

  /// Cuts all sharp corners of a polyline: how many, and how many the distances are too large for.
  ({int cut, int left}) chamferAll(int polyline, double da, double db) => using((arena) {
        final cut = arena<Size>(), left = arena<Size>();
        core.check(core.raw.ac_edit_chamfer_all(handle, polyline, da, db, cut, left));
        return (cut: cut.value, left: left.value);
      });

  /// Takes the piece between two places out of [target], or makes two of it at one place. Returns what
  /// is left.
  List<int> breakAt(int target, Point2 first, Point2 second) => using((arena) {
        const capacity = 4; // at most two pieces
        final out = arena<Uint64>(capacity);
        final count = arena<Size>();
        core.check(core.raw
            .ac_edit_break(handle, target, first.x, first.y, second.x, second.y, out, capacity, count));
        return List<int>.generate(math.min(count.value, capacity), (i) => out[i]);
      });

  /// Joins lines in line, arcs of one circle, or objects whose ends touch. Returns the joined objects,
  /// and how many of [ids] are in none.
  ({List<int> objects, int left}) join(List<int> ids) => using((arena) {
        final out = arena<Uint64>(ids.length + 1);
        final count = arena<Size>(), left = arena<Size>();
        core.check(core.raw.ac_edit_join(handle, _ids(arena, ids), ids.length, out, ids.length, count, left));
        return (objects: List<int>.generate(math.min(count.value, ids.length), (i) => out[i]), left: left.value);
      });

  /// Copies of [ids] by each of [maps], in one undo step. Returns the new objects.
  List<int> array(List<int> ids, List<Affine2> maps, {String? label}) => using((arena) {
        final cMaps = arena<Double>(math.max(1, maps.length * 6));
        for (final (i, m) in maps.indexed) {
          for (final (j, v) in [m.a, m.b, m.c, m.d, m.tx, m.ty].indexed) {
            cMaps[i * 6 + j] = v;
          }
        }
        const capacity = 20000; // 10,000 and the openings of walls
        final out = arena<Uint64>(capacity);
        final count = arena<Size>();
        final cLabel = label == null ? nullptr : label.toNativeUtf8(allocator: arena).cast<Char>();
        core.check(core.raw.ac_edit_array(
            handle, _ids(arena, ids), ids.length, cMaps, maps.length, cLabel, out, capacity, count));
        return List<int>.generate(math.min(count.value, capacity), (i) => out[i]);
      });

  /// Pastes all of [clip], made by [AiocadDocument.copy], moved by [by], onto [space]: 0, a floor, a sheet
  /// or a sketch. The new objects, and how many can't be there.
  ({List<int> objects, int left}) paste(AiocadDocument clip, {int space = 0, Point2 by = Point2.zero}) => using((arena) {
        final capacity = clip.list().length;
        final out = arena<Uint64>(capacity), n = arena<Size>(), left = arena<Size>();
        core.check(core.raw.ac_clip_paste(handle, clip.handle, space, by.x, by.y, out, capacity, n, left));
        return (objects: List<int>.generate(n.value, (i) => out[i]), left: left.value);
      });

  /// What [ids] look like as lines, and the box around them (null: nothing is drawn). Without ids,
  /// everything that is drawn. Too much for a preview is shown as boxes.
  ({Point2 min, Point2 max, List<List<Point2>> lines})? outline([List<int> ids = const []]) => using((arena) {
        const capacity = 50000;
        final xy = arena<Double>(capacity), box = arena<Double>(4);
        final n = arena<Size>();
        core.check(core.raw.ac_document_outline(handle, _ids(arena, ids), ids.length, box, xy, capacity, n));
        if (box[0].isNaN) return null;
        final lines = <List<Point2>>[];
        var line = <Point2>[];
        for (var i = 0; i + 1 < math.min(n.value, capacity); i += 2) {
          if (xy[i].isNaN) {
            lines.add(line);
            line = [];
          } else {
            line.add(Point2(xy[i], xy[i + 1]));
          }
        }
        return (min: Point2(box[0], box[1]), max: Point2(box[2], box[3]), lines: lines);
      });

  /// Gives [targets] the look of [source]. Returns how many changed.
  int match(int source, List<int> targets) => using((arena) {
        final changed = arena<Size>();
        core.check(core.raw.ac_edit_match(handle, source, _ids(arena, targets), targets.length, changed));
        return changed.value;
      });

  /// Breaks polylines into lines and arcs, and block inserts into what their block holds.
  /// Returns the new objects.
  List<int> explode(List<int> ids) => using((arena) {
        var capacity = 0;
        for (final id in ids) {
          capacity += entityType(id) == 'polyline' ? getPoints(id, 'vertices').length : list().length;
        }
        final out = arena<Uint64>(math.max(1, capacity));
        final count = arena<Size>();
        core.check(core.raw.ac_edit_explode(handle, _ids(arena, ids), ids.length, out, capacity, count));
        return List<int>.generate(math.min(count.value, capacity), (i) => out[i]);
      });

  /// Splits the segment of [polyline] nearest [pick] there. Returns the new vertex's index.
  int insertVertex(int polyline, Point2 pick) => using((arena) {
        final out = arena<Size>();
        core.check(core.raw.ac_edit_insert_vertex(handle, polyline, pick.x, pick.y, out));
        return out.value;
      });

  /// Joins the neighbours of a vertex with a straight segment.
  void removeVertex(int polyline, int index) =>
      core.check(core.raw.ac_edit_remove_vertex(handle, polyline, index));

  /// A hatch on the current layer filling the closed region around [pick] (bounded by
  /// [boundaries], or every visible drawing), with the shapes inside it as islands. Curves are
  /// followed within [tolerance] mm. Returns 0 if no closed region surrounds [pick].
  int hatchAt(Point2 pick, HatchFill fill, {required double tolerance, List<int> boundaries = const []}) =>
      using((arena) {
        final out = arena<Uint64>();
        core.check(core.raw.ac_edit_hatch_at(handle, _ids(arena, boundaries), boundaries.length, pick.x, pick.y,
            tolerance, fill.pattern.toNativeUtf8(allocator: arena).cast<Char>(), fill.scale, fill.angle, out));
        return out.value;
      });

  /// A hatch inside closed shapes (closed polylines, circles, whole ellipses, closed splines);
  /// shapes inside others become islands.
  int hatchObjects(List<int> ids, HatchFill fill, {required double tolerance}) => using((arena) {
        final out = arena<Uint64>();
        core.check(core.raw.ac_edit_hatch_objects(handle, _ids(arena, ids), ids.length, tolerance,
            fill.pattern.toNativeUtf8(allocator: arena).cast<Char>(), fill.scale, fill.angle, out));
        return out.value;
      });
}

/// How a new hatch fills: `SOLID` or a pattern name, with the pattern's scale and angle (degrees).
final class HatchFill {
  const HatchFill({this.pattern = 'SOLID', this.scale = 1, this.angle = 0});
  final String pattern;
  final double scale, angle;
  bool get solid => pattern == 'SOLID';
}

/// A named hatch pattern, with the scale that suits a millimetre drawing.
final class HatchPattern {
  const HatchPattern(this.name, this.suggestedScale);
  final String name;
  final double suggestedScale;
}

extension HatchPatterns on AiocadCore {
  /// The hatch patterns the core draws (LibreCAD's library), in display order.
  List<HatchPattern> hatchPatterns() {
    final text = readString((buf, cap, len) => raw.ac_hatch_patterns(buf, cap, len));
    return [
      for (final line in text.split('\n'))
        if (line.contains('\t'))
          HatchPattern(line.split('\t')[0], double.tryParse(line.split('\t')[1]) ?? 1),
    ];
  }
}

Pointer<Uint64> _ids(Arena arena, List<int> ids) {
  if (ids.isEmpty) return nullptr;
  final p = arena<Uint64>(ids.length);
  for (var i = 0; i < ids.length; i++) {
    p[i] = ids[i];
  }
  return p;
}

/// A hatch's own pattern lines (as DXF stores them: angle, base x, base y, offset x, offset y,
/// dash count, dashes…) scaled by [scale] and turned by [angleDeg] about the origin, as a
/// change of the hatch's pattern scale and angle moves them.
List<double> placePatternLines(List<double> lines, double scale, double angleDeg) {
  final a = angleDeg * math.pi / 180, co = math.cos(a), si = math.sin(a);
  final out = <double>[];
  var i = 0;
  while (i + 6 <= lines.length) {
    final n = lines[i + 5].toInt();
    if (n < 0 || i + 6 + n > lines.length) break;
    double x(double px, double py) => (co * px - si * py) * scale;
    double y(double px, double py) => (si * px + co * py) * scale;
    out
      ..add(lines[i] + angleDeg)
      ..add(x(lines[i + 1], lines[i + 2]))
      ..add(y(lines[i + 1], lines[i + 2]))
      ..add(x(lines[i + 3], lines[i + 4]))
      ..add(y(lines[i + 3], lines[i + 4]))
      ..add(n.toDouble());
    for (var k = 0; k < n; k++) {
      out.add(lines[i + 6 + k] * scale);
    }
    i += 6 + n;
  }
  return out;
}
