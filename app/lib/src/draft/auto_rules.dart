// SPDX-License-Identifier: GPL-3.0-or-later
// Constraints without picking them one by one: the Auto toggle, which keeps what drawing implies
// (a point snapped to an end stays there, a line drawn along an axis stays along it), and the
// command that finds what a selection nearly keeps.
import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'tools.dart';

/// A point given to a drawing tool, with what it was snapped to when Auto was on.
final class PlacedPoint {
  const PlacedPoint(this.at, {this.on, this.onCurve = false, this.tracked = false});
  final Point2 at;

  /// The point (or, [onCurve], the line or curve) it is on.
  final Anchor? on;
  final bool onCurve;

  /// Ortho or polar tracking placed it.
  final bool tracked;

  /// Keeps [mine], the part of the new object that is here, on what this was snapped to.
  RuleSuggestion? join(Anchor mine) => switch (on) {
    null => null,
    final on => RuleSuggestion(onCurve ? 'point_on_curve' : 'coincident', [
      [mine, on],
    ]),
  };

  /// Keeps the straight [segment] that was tracked from [from] to here along its axis.
  RuleSuggestion? along(PlacedPoint from, Anchor segment) {
    if (!tracked) return null;
    final d = at - from.at;
    final kind = d.y.abs() < 1e-9 ? 'horizontal' : (d.x.abs() < 1e-9 ? 'vertical' : null);
    return kind == null
        ? null
        : RuleSuggestion(kind, [
            [segment],
          ]);
  }
}

extension AutoRules on DraftTool {
  /// The point just given ([DraftTool.point]) with what Auto needs to know about it.
  PlacedPoint placed(Point2 p) {
    if (!auto) return PlacedPoint(p);
    final s = snap;
    if (s != null && s.kind == SnapKind.nearest && s.id != 0) {
      try {
        return PlacedPoint(p, on: doc.nearestPart(s.id, p, curve: true), onCurve: true);
      } on AiocadCoreException {
        return PlacedPoint(p); // a spline or a wall
      }
    }
    return PlacedPoint(p, on: anchorOf(doc, s), tracked: tracked);
  }

  /// In the transaction that draws: adds those of [rules] that say something new.
  void keep(Iterable<RuleSuggestion?> rules) {
    final all = rules.nonNulls.toList();
    if (auto && all.isNotEmpty) doc.addFittingRules(all);
  }
}

/// Constrain automatically: select objects, then review what was found and add it.
class AutoConstrainTool extends SelectionTool {
  AutoConstrainTool(super.host) {
    if (!selecting) selected();
  }

  /// Completes when the dialog has closed (tests await it).
  Future<void>? pending;

  @override
  DraftToolKind get kind => DraftToolKind.autoConstrain;
  @override
  String get name => l.toolAutoConstrain;
  @override
  String get prompt => selecting ? selectPrompt : l.promptAutoConstrain;
  @override
  Point2? get lastPoint => null;
  @override
  bool get takesPoints => selecting;

  @override
  void selected() {
    final ids = objects;
    pending = Future(() => runAsync(() async {
      final rules = await host.reviewRules(ids);
      if (rules != null && rules.isNotEmpty) {
        host.session.edit(l.opConstrain, () {
          for (final s in rules) {
            for (final anchors in s.each) {
              final id = doc.createEntity('constraint');
              doc.setString(id, 'kind', s.kind);
              doc.setAnchors(id, 'anchors', anchors);
            }
          }
        });
      }
      finish();
    }));
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}
