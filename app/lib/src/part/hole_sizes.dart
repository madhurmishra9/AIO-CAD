// SPDX-License-Identifier: GPL-3.0-or-later
// Holes for metric screws, M2 to M24 (mm). Clearance: ISO 273. Thread: the drill for a coarse ISO
// thread. Counterbore: room for the head of a cap screw (ISO 4762) with a little to spare.
// Countersink: 90°, as wide as the head of ISO 10642 at its sharp corner; there is none for M2, M2.5,
// M18, M22 and M24.

/// What a hole is for: a screw that passes through it, closely or loosely, or its thread.
enum HoleFit { close, normal, loose, thread }

final class HoleSize {
  const HoleSize(this.name, this.size, this.close, this.normal, this.loose, this.drill, this.head, this.headDepth, [this.sunk]);

  /// "M6"
  final String name;
  final double size, close, normal, loose, drill;

  /// Of the counterbore: its diameter and depth.
  final double head, headDepth;

  /// The countersink's diameter.
  final double? sunk;

  double diameter(HoleFit fit) => switch (fit) {
    HoleFit.close => close,
    HoleFit.normal => normal,
    HoleFit.loose => loose,
    HoleFit.thread => drill,
  };
}

const holeSizes = [
  HoleSize('M2', 2, 2.2, 2.4, 2.6, 1.6, 4.4, 2.4),
  HoleSize('M2.5', 2.5, 2.7, 2.9, 3.1, 2.05, 5.5, 2.9),
  HoleSize('M3', 3, 3.2, 3.4, 3.6, 2.5, 6.5, 3.4, 6.72),
  HoleSize('M4', 4, 4.3, 4.5, 4.8, 3.3, 8, 4.4, 8.96),
  HoleSize('M5', 5, 5.3, 5.5, 5.8, 4.2, 10, 5.4, 11.2),
  HoleSize('M6', 6, 6.4, 6.6, 7, 5, 11, 6.4, 13.44),
  HoleSize('M8', 8, 8.4, 9, 10, 6.8, 15, 8.6, 17.92),
  HoleSize('M10', 10, 10.5, 11, 12, 8.5, 18, 10.6, 22.4),
  HoleSize('M12', 12, 13, 13.5, 14.5, 10.2, 20, 12.6, 26.88),
  HoleSize('M14', 14, 15, 15.5, 16.5, 12, 24, 14.6, 30.8),
  HoleSize('M16', 16, 17, 17.5, 18.5, 14, 26, 16.6, 33.6),
  HoleSize('M18', 18, 19, 20, 21, 15.5, 30, 18.6),
  HoleSize('M20', 20, 21, 22, 24, 17.5, 33, 20.6, 40.32),
  HoleSize('M22', 22, 23, 24, 26, 19.5, 36, 22.8),
  HoleSize('M24', 24, 25, 26, 28, 21, 40, 24.8),
];

/// The size and fit a hole has, or null if it is none of the table's.
(HoleSize, HoleFit)? holeSizeOf(double diameter, String thread) {
  bool same(double d) => (d - diameter).abs() < 1e-6;
  for (final h in holeSizes) {
    if (thread.isNotEmpty) {
      if (h.name == thread && same(h.drill)) return (h, HoleFit.thread);
      continue;
    }
    for (final fit in const [HoleFit.normal, HoleFit.close, HoleFit.loose]) {
      if (same(h.diameter(fit))) return (h, fit);
    }
  }
  return null;
}
