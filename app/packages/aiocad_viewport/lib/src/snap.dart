// SPDX-License-Identifier: GPL-3.0-or-later
import 'document.dart' show Point2;

/// Object snap kinds; `bit` matches AC_SNAP_* in bindings/aiocad_core.h.
enum SnapKind {
  endpoint(1 << 0, 'Endpoint'),
  midpoint(1 << 1, 'Midpoint'),
  centre(1 << 2, 'Centre'),
  quadrant(1 << 3, 'Quadrant'),
  intersection(1 << 4, 'Intersection'),
  perpendicular(1 << 5, 'Perpendicular'),
  tangent(1 << 6, 'Tangent'),
  insertion(1 << 7, 'Insertion'),
  node(1 << 8, 'Node'),
  nearest(1 << 9, 'Nearest'),
  grid(1 << 10, 'Grid');

  const SnapKind(this.bit, this.label);
  final int bit;
  final String label;

  static SnapKind? fromBit(int bit) {
    for (final k in values) {
      if (k.bit == bit) return k;
    }
    return null;
  }

  static int mask(Iterable<SnapKind> kinds) => kinds.fold(0, (m, k) => m | k.bit);

  /// The default set: everything but nearest and grid (as AutoCAD's running snaps).
  static const defaults = {endpoint, midpoint, centre, quadrant, intersection, perpendicular, tangent, insertion, node};
}

/// A snapped point. `kind` null: nothing to snap to; `point` is then the cursor.
final class Snap {
  const Snap(this.point, this.kind, [this.id = 0, this.id2 = 0]);
  final Point2 point;
  final SnapKind? kind;

  /// The entity snapped to; `id2` is an intersection's other entity.
  final int id, id2;

  bool get snapped => kind != null;

  @override
  String toString() => 'Snap(${kind?.label ?? 'none'} at $point, #$id${id2 != 0 ? ' #$id2' : ''})';
}
