// SPDX-License-Identifier: GPL-3.0-or-later
// Typed point input for Draft tools (as AutoCAD): absolute `x,y`, relative `@dx,dy`, polar
// `@d<a` (or `d<a` from the origin), and a bare distance along the cursor's direction from the
// last point ("direct distance entry"). Every number is an expression with units and
// variables, evaluated by the engine.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

sealed class PointInput {
  const PointInput();
}

/// A world point (mm).
final class AbsolutePoint extends PointInput {
  const AbsolutePoint(this.point);
  final Point2 point;
}

/// An offset (mm) from the last point.
final class RelativePoint extends PointInput {
  const RelativePoint(this.delta);
  final Point2 delta;
}

/// One value: a distance (mm) along the direction from the last point to the cursor, or what
/// the tool asks for (an angle, a factor).
final class DistanceInput extends PointInput {
  const DistanceInput(this.distance);
  final double distance;
}

/// Evaluates one expression: a length in mm, or an angle in degrees.
typedef Evaluate = double Function(String text, ExprExpect expect);

/// An evaluator through the engine for [document]'s units and variables.
Evaluate engineEvaluator(AiocadCore core, AiocadDocument document) =>
    (text, expect) => core.evaluate(text, document: document, expect: expect).value;

/// Parses [text] as point input, or returns null if it isn't one (a command or tool option,
/// say). Throws [ExpressionError] when it is point input with a bad expression.
PointInput? parsePointInput(String text, Evaluate evaluate, {ExprExpect single = ExprExpect.length}) {
  var t = text.trim();
  if (t.isEmpty) return null;
  // Starting with a letter: an alias or option ("L", "close"), unless it parses as a number
  // with a variable or unit ("w/2", "pi*10"): those need an operator or digit to count.
  final relative = t.startsWith('@');
  if (relative) t = t.substring(1).trim();
  final polar = _splitTopLevel(t, '<');
  if (polar.length == 2) {
    final d = evaluate(polar[0], ExprExpect.length);
    final a = evaluate(polar[1], ExprExpect.angle) * math.pi / 180;
    final delta = Point2(d * math.cos(a), d * math.sin(a));
    return relative ? RelativePoint(delta) : AbsolutePoint(delta);
  }
  final parts = _splitTopLevel(t, ',');
  if (parts.length == 2) {
    final p = Point2(evaluate(parts[0], ExprExpect.length), evaluate(parts[1], ExprExpect.length));
    return relative ? RelativePoint(p) : AbsolutePoint(p);
  }
  if (parts.length > 2 || polar.length > 2) {
    throw const ExpressionError('a point is x,y, @dx,dy or @distance<angle', -1);
  }
  if (relative) throw const ExpressionError('after @ give dx,dy or distance<angle', -1);
  if (RegExp(r'^[A-Za-z_]+$').hasMatch(t)) return null; // a word: command or option
  return DistanceInput(evaluate(t, single));
}

/// Splits at [sep] outside parentheses.
List<String> _splitTopLevel(String s, String sep) {
  final out = <String>[];
  var depth = 0, start = 0;
  for (var i = 0; i < s.length; ++i) {
    final c = s[i];
    if (c == '(') ++depth;
    if (c == ')') --depth;
    if (c == sep && depth == 0) {
      out.add(s.substring(start, i));
      start = i + 1;
    }
  }
  out.add(s.substring(start));
  return out;
}

/// Constrains `p` to the nearest multiple of `stepDeg` around `from` when it is within
/// `withinDeg` of it (polar tracking; ortho is a 90° step with any tolerance).
Point2 trackPolar(Point2 from, Point2 p, double stepDeg, {double withinDeg = 180}) {
  final d = p - from;
  final r = math.sqrt(d.x * d.x + d.y * d.y);
  if (r == 0) return p;
  final a = math.atan2(d.y, d.x) * 180 / math.pi;
  final snapped = (a / stepDeg).round() * stepDeg;
  if ((a - snapped).abs() > withinDeg) return p;
  final rad = snapped * math.pi / 180;
  // Keep the projection of the cursor onto the tracking ray, as AutoCAD does.
  final along = d.x * math.cos(rad) + d.y * math.sin(rad);
  return Point2(from.x + along * math.cos(rad), from.y + along * math.sin(rad));
}
