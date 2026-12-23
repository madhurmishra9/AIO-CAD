// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:math' as math;
import 'dart:ui' show Offset, Rect, Size;

import 'package:flutter/foundation.dart' show immutable;

import 'aiocad_core_bindings.g.dart' show ac_view_2d;
import 'document.dart' show Point2;

/// The plan view of Draft mode: which world point (mm) is at the centre and how many mm one
/// device pixel spans. Converts between world mm and the widget's logical pixels (origin top
/// left, y down). Pan and zoom are pure functions, the same ones the engine applies, so a
/// controller can predict the view before the engine's next frame.
@immutable
final class View2D {
  const View2D({
    this.cx = 0,
    this.cy = 0,
    this.mmPerPixel = 1,
    this.width = 0,
    this.height = 0,
    this.gridMinor = 10,
    this.active = false,
    this.pixelRatio = 1,
    this.seq = 0,
  });

  factory View2D.fromNative(ac_view_2d v, double pixelRatio) => View2D(
        cx: v.cx,
        cy: v.cy,
        mmPerPixel: v.mm_per_pixel,
        width: v.width,
        height: v.height,
        gridMinor: v.grid_minor,
        active: v.active != 0,
        pixelRatio: pixelRatio,
        seq: v.seq,
      );

  final double cx, cy;

  /// World mm per device pixel.
  final double mmPerPixel;

  /// The frame in device pixels.
  final int width, height;

  /// Minor grid spacing in mm; major lines are every ten.
  final double gridMinor;
  final bool active;

  /// Device pixels per logical pixel.
  final double pixelRatio;

  /// The engine's change counter (wraps).
  final int seq;

  double get mmPerLogicalPixel => mmPerPixel * pixelRatio;
  Size get logicalSize => Size(width / pixelRatio, height / pixelRatio);

  Offset worldToScreen(Point2 p) => Offset(
        ((p.x - cx) / mmPerPixel + width / 2) / pixelRatio,
        (height / 2 - (p.y - cy) / mmPerPixel) / pixelRatio,
      );

  Point2 screenToWorld(Offset o) {
    final px = o.dx * pixelRatio, py = o.dy * pixelRatio;
    return Point2(cx + (px - width / 2) * mmPerPixel, cy + (height / 2 - py) * mmPerPixel);
  }

  /// The world rectangle on screen (x right, y up; top > bottom in world terms).
  ({Point2 min, Point2 max}) get visible {
    final hw = width * mmPerPixel / 2, hh = height * mmPerPixel / 2;
    return (min: Point2(cx - hw, cy - hh), max: Point2(cx + hw, cy + hh));
  }

  /// Screen rectangle of a world box.
  Rect screenRect(Point2 a, Point2 b) => Rect.fromPoints(worldToScreen(a), worldToScreen(b));

  /// The drawing follows a drag of `logicalDelta`.
  View2D panned(Offset logicalDelta) => copyWith(
        cx: cx - logicalDelta.dx * pixelRatio * mmPerPixel,
        cy: cy + logicalDelta.dy * pixelRatio * mmPerPixel,
      );

  /// mm per pixel × factor (> 1 zooms out), keeping the world point under `logicalFocal` still.
  View2D zoomedAt(double factor, Offset logicalFocal) {
    final ox = logicalFocal.dx * pixelRatio - width / 2, oy = height / 2 - logicalFocal.dy * pixelRatio;
    final wx = cx + ox * mmPerPixel, wy = cy + oy * mmPerPixel;
    final mpp = (mmPerPixel * factor).clamp(1e-6, 1e7).toDouble();
    return copyWith(cx: wx - ox * mpp, cy: wy - oy * mpp, mmPerPixel: mpp);
  }

  View2D copyWith({double? cx, double? cy, double? mmPerPixel, double? pixelRatio}) => View2D(
        cx: cx ?? this.cx,
        cy: cy ?? this.cy,
        mmPerPixel: mmPerPixel ?? this.mmPerPixel,
        width: width,
        height: height,
        gridMinor: gridMinor,
        active: active,
        pixelRatio: pixelRatio ?? this.pixelRatio,
        seq: seq,
      );

  /// Same camera (centre and scale) within rounding.
  bool sameCamera(View2D o) =>
      (cx - o.cx).abs() <= 1e-9 * math.max(1, cx.abs()) &&
      (cy - o.cy).abs() <= 1e-9 * math.max(1, cy.abs()) &&
      (mmPerPixel - o.mmPerPixel).abs() <= 1e-12 * math.max(1, mmPerPixel);

  @override
  bool operator ==(Object other) =>
      other is View2D &&
      other.cx == cx &&
      other.cy == cy &&
      other.mmPerPixel == mmPerPixel &&
      other.width == width &&
      other.height == height &&
      other.gridMinor == gridMinor &&
      other.active == active &&
      other.pixelRatio == pixelRatio &&
      other.seq == seq;

  @override
  int get hashCode => Object.hash(cx, cy, mmPerPixel, width, height, gridMinor, active, pixelRatio, seq);

  @override
  String toString() => 'View2D(($cx, $cy), $mmPerPixel mm/px, ${width}x$height, grid $gridMinor)';
}
