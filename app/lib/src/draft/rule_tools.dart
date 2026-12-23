// SPDX-License-Identifier: GPL-3.0-or-later
// Constraint tools: each picks the parts of objects its constraint joins (an end, a centre, a
// polyline segment), then adds it. The Constrain bar covers whole objects that are selected.
import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'constraint_ui.dart' show ruleLabel;
import 'tools.dart';

/// The constraint each tool adds.
const ruleOfTool = {
  DraftToolKind.ruleCoincident: 'coincident',
  DraftToolKind.rulePointOnCurve: 'point_on_curve',
  DraftToolKind.ruleMidpoint: 'midpoint',
  DraftToolKind.ruleHorizontal: 'horizontal',
  DraftToolKind.ruleVertical: 'vertical',
  DraftToolKind.ruleParallel: 'parallel',
  DraftToolKind.rulePerpendicular: 'perpendicular',
  DraftToolKind.ruleTangent: 'tangent',
  DraftToolKind.ruleEqual: 'equal',
  DraftToolKind.ruleConcentric: 'concentric',
  DraftToolKind.ruleSymmetric: 'symmetric',
  DraftToolKind.ruleFixed: 'fixed',
};

/// What a pick must be.
enum _Pick { point, line, round, curve }

class RuleTool extends DraftTool {
  RuleTool(super.host, this.kind) : rule = ruleOfTool[kind]!;

  @override
  final DraftToolKind kind;
  final String rule;

  /// Horizontal and Vertical: two points instead of a line. Fixed: an object instead of a point.
  bool _other = false;
  final _picked = <Anchor>[];

  List<_Pick> get _picks => switch (rule) {
    'coincident' => const [_Pick.point, _Pick.point],
    'point_on_curve' => const [_Pick.point, _Pick.curve],
    'midpoint' => const [_Pick.point, _Pick.line],
    'horizontal' || 'vertical' => _other ? const [_Pick.point, _Pick.point] : const [_Pick.line],
    'parallel' || 'perpendicular' => const [_Pick.line, _Pick.line],
    'concentric' => const [_Pick.round, _Pick.round],
    'symmetric' => const [_Pick.point, _Pick.point, _Pick.line],
    'fixed' => _other ? const [_Pick.curve] : const [_Pick.point],
    _ => const [_Pick.curve, _Pick.curve], // tangent, equal
  };
  _Pick get _now => _picks[_picked.length];

  @override
  String get name => ruleLabel(l, rule);
  @override
  String get prompt {
    final first = _picked.isEmpty || rule == 'midpoint' || rule == 'point_on_curve';
    return switch (_now) {
      _Pick.point => first ? l.promptRulePoint : l.promptRulePoint2,
      _Pick.line =>
        rule == 'symmetric' ? l.promptRuleAxis : (first ? l.promptRuleLine : l.promptRuleLine2),
      _Pick.round => first ? l.promptRuleRound : l.promptRuleRound2,
      _Pick.curve => first ? l.promptRuleCurve : l.promptRuleCurve2,
    };
  }

  @override
  List<ToolOption> get options => [
    if (_picked.isEmpty && (rule == 'horizontal' || rule == 'vertical'))
      _other ? ToolOption('Line', l.toolLine) : ToolOption('Points', l.optionTwoPoints),
    if (rule == 'fixed') _other ? ToolOption('Point', l.toolPoint) : ToolOption('Object', l.optionObject),
  ];

  @override
  bool option(String text) {
    if (!options.any((o) => o.matches(text))) return false;
    _other = !_other;
    return true;
  }

  @override
  Point2? get lastPoint => null;
  @override
  bool get picksEntity => true;
  @override
  bool get picksAxes => true;
  @override
  void point(Point2 p) {}
  @override
  void value(double v, Point2 cursor) => throw StateError(l.draftPickObject);

  /// The part of [id] a pick at [at] means. Throws if it isn't what is asked for.
  Anchor _part(int id, Point2 at) {
    switch (_now) {
      case _Pick.point:
        // Beside an axis, but nowhere near the origin.
        if (doc.entityType(id) == 'sketch' && at.x.abs() + at.y.abs() > 14 * host.pixelSize) {
          throw StateError(l.promptRulePoint);
        }
        return doc.nearestPart(id, at);
      case _Pick.line:
        return lineAnchorAt(doc, id, at)?.anchor ?? (throw StateError(l.draftPickLine));
      case _Pick.round:
        if (doc.entityType(id) == 'ellipse') return Anchor(id);
        return circleAnchorAt(doc, id, at)?.anchor ?? (throw StateError(l.draftPickRound));
      case _Pick.curve:
        final part = doc.nearestPart(id, at, curve: true);
        return rule == 'fixed' ? Anchor(id) : part;
    }
  }

  @override
  void pickEntity(int id, Point2 at) {
    final part = _part(id, at);
    if (_picked.contains(part)) throw StateError(l.draftPickAnother);
    _picked.add(part);
    if (_picked.length < _picks.length) return;
    try {
      host.session.edit(l.opConstrain, strict: true, () {
        final rule = doc.createEntity('constraint');
        doc.setString(rule, 'kind', this.rule);
        doc.setAnchors(rule, 'anchors', _picked);
      });
      finish();
    } on AiocadCoreException {
      _picked.removeLast(); // pick something else
      rethrow;
    }
  }

  @override
  List<Preview> preview(Point2 cursor) {
    Anchor? next;
    if (hovered != 0) {
      try {
        next = _part(hovered, cursor);
      } on StateError {
        // Not something this constraint can take.
      } on AiocadCoreException {
        // Likewise.
      }
    }
    return [
      for (final a in _picked) ..._show(a),
      if (next != null && !_picked.contains(next)) ..._show(next),
    ];
  }

  static final _side = RegExp(r'^s\d'); // not "start"

  /// A mark on a point; a polyline's segment is drawn over (whole objects light up themselves).
  List<Preview> _show(Anchor a) {
    if (!doc.exists(a.id)) return const [];
    if (_side.hasMatch(a.part)) {
      final v = doc.getPoints(a.id, 'vertices');
      final i = int.parse(a.part.substring(1));
      final p = v[i], q = v[(i + 1) % v.length];
      final arc = p.w == 0 ? null : circleAnchorAt(doc, a.id, _onArc(p, q));
      if (arc == null) return [PreviewLine(Point2(p.x, p.y), Point2(q.x, q.y), strong: true)];
      return [PreviewMark(_onArc(p, q))];
    }
    if (a.part == 'xaxis' || a.part == 'yaxis') {
      final far = 1e4 * host.pixelSize;
      final to = a.part == 'xaxis' ? Point2(far, 0) : Point2(0, far);
      return [PreviewLine(to * -1, to, strong: true)];
    }
    if (a.part.isEmpty && doc.entityType(a.id) != 'point') {
      final line = lineAnchorAt(doc, a.id, Point2.zero);
      return line == null ? const [] : [PreviewLine(line.a, line.b, strong: true)];
    }
    return [PreviewMark(doc.anchorPoint(a))];
  }

  /// The middle of a polyline arc: a bulge is the sagitta over half the chord, to the right.
  static Point2 _onArc(PointW p, PointW q) =>
      Point2((p.x + q.x) / 2 + p.w * (q.y - p.y) / 2, (p.y + q.y) / 2 - p.w * (q.x - p.x) / 2);
}
