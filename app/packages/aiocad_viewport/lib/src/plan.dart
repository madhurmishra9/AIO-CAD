// SPDX-License-Identifier: GPL-3.0-or-later
// Plan mode queries (M3): the room schedule and the spaces the walls enclose.
import 'dart:convert';
import 'dart:ffi';

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';
import 'document.dart';

/// One row of the room schedule. Areas in mm², the perimeter in mm.
final class ScheduleRow {
  const ScheduleRow(
    this.room,
    this.name,
    this.carpet,
    this.builtUp,
    this.perimeter,
  );
  final int room; // 0 for an unnamed space
  final String name;
  final double carpet, builtUp, perimeter;
}

/// A space closed by walls (or by walls and the plot): its boundary inside the wall faces.
final class PlanSpace {
  const PlanSpace(this.enclosed, this.room, this.carpet, this.ring);
  final bool enclosed;
  final int room; // the room object labelling it, or 0
  final double carpet;
  final List<Point2> ring;

  /// A point well inside the ring, for a room label: the centre of the widest span across it
  /// at half its height.
  Point2 get interiorPoint {
    var lo = double.infinity, hi = -double.infinity;
    for (final q in ring) {
      lo = lo < q.y ? lo : q.y;
      hi = hi > q.y ? hi : q.y;
    }
    final y = (lo + hi) / 2;
    final xs = <double>[];
    for (var i = 0, j = ring.length - 1; i < ring.length; j = i++) {
      final a = ring[i], b = ring[j];
      if ((a.y > y) != (b.y > y)) {
        xs.add(a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y));
      }
    }
    xs.sort();
    var best = ring.isEmpty ? Point2.zero : ring.first;
    var width = -1.0;
    for (var i = 0; i + 1 < xs.length; i += 2) {
      if (xs[i + 1] - xs[i] > width) {
        width = xs[i + 1] - xs[i];
        best = Point2((xs[i] + xs[i + 1]) / 2, y);
      }
    }
    return best;
  }

  /// Whether p is inside the ring (even-odd).
  bool contains(Point2 p) {
    var inside = false;
    for (var i = 0, j = ring.length - 1; i < ring.length; j = i++) {
      final a = ring[i], b = ring[j];
      if ((a.y > p.y) != (b.y > p.y) &&
          p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
        inside = !inside;
      }
    }
    return inside;
  }
}

/// The plan derived from the document's walls, openings, columns, rooms and plot.
final class PlanInfo {
  const PlanInfo(
    this.rows,
    this.carpet,
    this.builtUp,
    this.floorBuiltUp,
    this.spaces,
    this.roomProblems,
  );
  final List<ScheduleRow> rows;
  final double carpet, builtUp, floorBuiltUp;
  final List<PlanSpace> spaces;

  /// Rooms whose label isn't in a space of their own, with the reason.
  final Map<int, String> roomProblems;

  /// The enclosed space under p, if any.
  PlanSpace? spaceAt(Point2 p) {
    for (final s in spaces) {
      if (s.enclosed && s.contains(p)) return s;
    }
    return null;
  }

  factory PlanInfo.fromJson(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    double n(Object? v) => (v as num).toDouble();
    return PlanInfo(
      [
        for (final r in j['rows'] as List)
          ScheduleRow(
            r['room'] as int,
            r['name'] as String,
            n(r['carpet']),
            n(r['built_up']),
            n(r['perimeter']),
          ),
      ],
      n(j['carpet']),
      n(j['built_up']),
      n(j['floor_built_up']),
      [
        for (final s in j['spaces'] as List)
          PlanSpace(s['enclosed'] as bool, s['room'] as int, n(s['carpet']), [
            for (var i = 0; i + 1 < (s['ring'] as List).length; i += 2)
              Point2(n((s['ring'] as List)[i]), n((s['ring'] as List)[i + 1])),
          ]),
      ],
      {
        for (final r in j['rooms'] as List)
          if ((r['problem'] as String).isNotEmpty)
            r['id'] as int: r['problem'] as String,
      },
    );
  }
}

/// What typing a length into an automatic dimension changes.
enum PlanDimensionEdit { none, wall, opening, width, thickness }

/// An automatic dimension of the plan.
final class PlanDimension {
  const PlanDimension(this.index, this.value, this.text, this.rotation, this.from, this.to);
  final int index;

  /// The length (mm), and as it is drawn.
  final double value;
  final String text;

  /// The direction it is measured in (degrees, over -90 up to 90).
  final double rotation;

  /// What moves when its left or lower end does, and its right or upper one.
  final PlanDimensionEdit from, to;
}

List<Point2> _ring(Object? v) {
  final a = v as List;
  return [for (var i = 0; i + 1 < a.length; i += 2) Point2((a[i] as num).toDouble(), (a[i + 1] as num).toDouble())];
}

/// A stair worked out: how many rises it has, how high each is, and where its steps are.
final class StairInfo {
  StairInfo.fromJson(Map<String, dynamic> j)
    : rises = j['rises'] as int,
      rise = (j['rise'] as num).toDouble(),
      height = (j['height'] as num).toDouble(),
      warning = j['warning'] as String,
      steps = [for (final s in j['steps'] as List) _ring((s as Map)['ring'])],
      path = _ring(j['path']);

  final int rises;
  final double rise, height;

  /// Why it isn't comfortable to walk, or ''.
  final String warning;
  final List<List<Point2>> steps;

  /// The middle of the way up.
  final List<Point2> path;
}

/// A roof worked out.
final class RoofInfo {
  RoofInfo.fromJson(Map<String, dynamic> j)
    : problem = j['problem'] as String,
      base = (j['base'] as num).toDouble(),
      top = (j['top'] as num).toDouble(),
      walls = [for (final r in j['walls'] as List) _ring(r)],
      eaves = [for (final r in j['eaves'] as List) _ring(r)];

  /// Why it is shown flat, or ''.
  final String problem;

  /// Where it stands and its highest point, above its floor (mm).
  final double base, top;

  /// The outlines it stands on, and those with the overhang.
  final List<List<Point2>> walls, eaves;
}

/// A floor of the building (ADR-023). The ground floor is the drawing itself; every other one is a
/// level, which owns what is on it.
final class FloorInfo {
  const FloorInfo(this.id, this.name, this.order, this.floor, this.height, this.slab, this.below);

  factory FloorInfo.fromJson(Map<String, dynamic> j) => FloorInfo(
    j['id'] as int,
    j['name'] as String,
    j['order'] as int,
    (j['floor'] as num).toDouble(),
    (j['height'] as num).toDouble(),
    (j['slab'] as num).toDouble(),
    j['below'] as bool,
  );

  /// The level, or 0 for the ground floor.
  final int id;

  /// As given; the ground floor's can be empty.
  final String name;

  /// 1, 2... above the ground floor, -1, -2... below it.
  final int order;

  /// Where one walks above the ground floor, how high it is to the floor above, and how thick its
  /// slab is (mm).
  final double floor, height, slab;

  /// The plan shows the floor below it, faintly.
  final bool below;
}

extension PlanQueries on AiocadDocument {
  /// The automatic dimension of [floor] (a level, or 0 for the ground floor) drawn at [p], within [tolerance] mm.
  PlanDimension? planDimensionAt(Point2 p, double tolerance, {int floor = 0}) {
    final text = core.readString((b, c, l) => core.raw.ac_plan_dimension_at(handle, floor, p.x, p.y, tolerance, b, c, l));
    if (text.isEmpty) return null;
    final j = jsonDecode(text) as Map<String, dynamic>;
    return PlanDimension(
      j['index'] as int,
      (j['value'] as num).toDouble(),
      j['text'] as String,
      (j['rotation'] as num).toDouble(),
      PlanDimensionEdit.values[j['from'] as int],
      PlanDimensionEdit.values[j['to'] as int],
    );
  }

  /// Gives [d] the length [value] (mm), in the open transaction: its right or upper end moves or,
  /// with [moveFrom], its left or lower one.
  void setPlanDimension(PlanDimension d, double value, {bool moveFrom = false, int floor = 0}) =>
      core.check(core.raw.ac_edit_plan_dimension(handle, floor, d.index, value, moveFrom ? 1 : 0));

  /// A floor's rooms and spaces: of a level, or 0 for the ground floor.
  PlanInfo planInfo({int floor = 0}) => PlanInfo.fromJson(
    core.readString((b, c, l) => core.raw.ac_plan_info(handle, floor, b, c, l)),
  );

  /// The floors of the building from the lowest to the highest, with the open transaction.
  List<FloorInfo> get floors => [
    for (final f in jsonDecode(core.readString((b, c, l) => core.raw.ac_plan_floors(handle, b, c, l))) as List)
      FloorInfo.fromJson(f as Map<String, dynamic>),
  ];

  int _level(int Function(Pointer<Uint64> out, Arena arena) make) => using((arena) {
    final out = arena<Uint64>();
    core.check(make(out, arena));
    return out.value;
  });

  /// A new level right above (or below) floor [beside], as high as that one.
  int addFloor(String name, {int beside = 0, bool above = true}) => _level((out, arena) =>
      core.raw.ac_plan_add_floor(handle, name.toNativeUtf8(allocator: arena).cast(), beside, above ? 1 : 0, out));

  /// A new level right above [floor] with its walls, their doors and windows, columns, beams and slabs.
  /// [drawing]: also its furniture, lines, text, dimensions and hatches. [roofsUp]: its roofs move up
  /// to the new one.
  int copyFloor(int floor, String name, {bool rooms = false, bool stairs = false, bool drawing = false, bool roofsUp = false}) =>
      _level((out, arena) => core.raw.ac_plan_copy_floor(
          handle,
          floor,
          name.toNativeUtf8(allocator: arena).cast(),
          (rooms ? AC_FLOOR_ROOMS : 0) |
              (stairs ? AC_FLOOR_STAIRS : 0) |
              (drawing ? AC_FLOOR_DRAWING : 0) |
              (roofsUp ? AC_FLOOR_ROOFS_UP : 0),
          out));

  /// The stair [id] of a floor worked out, or one that isn't there yet by its [properties].
  StairInfo stairInfo({int floor = 0, int id = 0, Map<String, Object> properties = const {}}) => using((arena) {
    final options = jsonEncode(id != 0 ? {'id': id} : properties).toNativeUtf8(allocator: arena).cast<Char>();
    return StairInfo.fromJson(
      jsonDecode(core.readString((b, c, l) => core.raw.ac_plan_stair(handle, floor, options, b, c, l))) as Map<String, dynamic>,
    );
  });

  RoofInfo roofInfo(int id) => RoofInfo.fromJson(
    jsonDecode(core.readString((b, c, l) => core.raw.ac_plan_roof(handle, id, b, c, l))) as Map<String, dynamic>,
  );

  /// Moves a level up among the floors, or down with [steps] < 0. It can pass the ground floor.
  void moveFloor(int level, int steps) => core.check(core.raw.ac_plan_move_floor(handle, level, steps));
}
