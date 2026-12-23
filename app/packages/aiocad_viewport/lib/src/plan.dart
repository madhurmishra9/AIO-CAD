// SPDX-License-Identifier: GPL-3.0-or-later
// Plan mode queries (M3): the room schedule and the spaces the walls enclose.
import 'dart:convert';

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

extension PlanQueries on AiocadDocument {
  /// The automatic dimension drawn at [p], within [tolerance] mm.
  PlanDimension? planDimensionAt(Point2 p, double tolerance) {
    final text = core.readString((b, c, l) => core.raw.ac_plan_dimension_at(handle, p.x, p.y, tolerance, b, c, l));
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
  void setPlanDimension(PlanDimension d, double value, {bool moveFrom = false}) =>
      core.check(core.raw.ac_edit_plan_dimension(handle, d.index, value, moveFrom ? 1 : 0));

  /// The plan as it stands, including the open transaction.
  PlanInfo planInfo() => PlanInfo.fromJson(
    core.readString((b, c, l) => core.raw.ac_plan_info(handle, b, c, l)),
  );
}
