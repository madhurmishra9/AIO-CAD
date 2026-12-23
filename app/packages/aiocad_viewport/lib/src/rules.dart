// SPDX-License-Identifier: GPL-3.0-or-later
// Constraints (M4, ADR-020): what fits a selection, and the state of the ones there are.
import 'dart:convert';
import 'dart:ffi';

import 'package:ffi/ffi.dart';

import 'document.dart';
import 'job.dart';

/// One kind of constraint that fits a selection, with the anchors of each one to add.
final class RuleSuggestion {
  const RuleSuggestion(this.kind, this.each);
  final String kind;
  final List<List<Anchor>> each;
}

/// Where a constraint's glyph goes (world mm). A constraint can have several.
final class RuleGlyph {
  const RuleGlyph(this.rule, this.kind, this.at);
  final int rule;
  final String kind;
  final Point2 at;
}

/// The state of a document's constraints at a revision.
final class RuleState {
  const RuleState({
    this.revision = 0,
    this.dof = 0,
    this.groups = 0,
    this.skipped = 0,
    this.free = const {},
    this.full = const {},
    this.conflict = const {},
    this.broken = const {},
    this.redundant = const {},
    this.glyphs = const [],
  });

  factory RuleState.fromJson(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    Set<int> ids(String key) => (j[key] as List).cast<int>().toSet();
    return RuleState(
      revision: j['revision'] as int,
      dof: j['dof'] as int,
      groups: j['groups'] as int,
      skipped: j['skipped'] as int,
      free: ids('free'),
      full: ids('full'),
      conflict: ids('conflict'),
      broken: ids('broken'),
      redundant: {for (final r in j['redundant'] as List) (r as List)[0] as int: (r[1] as List).cast<int>()},
      glyphs: [
        for (final g in (j['glyphs'] as List).cast<List<dynamic>>())
          RuleGlyph(g[0] as int, g[1] as String, Point2((g[2] as num).toDouble(), (g[3] as num).toDouble())),
      ],
    );
  }

  final int revision;

  /// Degrees of freedom left in the constrained geometry.
  final int dof;

  /// Groups of geometry joined by constraints; [skipped] ones were too large to analyse.
  final int groups, skipped;

  /// Constrained geometry that can still move, that can't, and that doesn't fit its constraints.
  final Set<int> free, full, conflict;

  /// The constraints that don't hold.
  final Set<int> broken;

  /// Constraints that say nothing new, with the ones that imply them.
  final Map<int, List<int>> redundant;
  final List<RuleGlyph> glyphs;
}

extension DocumentRules on AiocadDocument {
  /// Does a constraint or driving dimension hold [id]?
  bool isConstrained(int id) => core.raw.ac_document_is_constrained(handle, id) != 0;

  /// The constraints that fit [ids], best first; ones that exist already are left out.
  List<RuleSuggestion> suggestRules(List<int> ids) => using((arena) {
        final p = arena<Uint64>(ids.isEmpty ? 1 : ids.length);
        for (var i = 0; i < ids.length; i++) {
          p[i] = ids[i];
        }
        final text = core
            .readString((buf, cap, len) => core.raw.ac_document_suggest_rules(handle, p, ids.length, buf, cap, len));
        return [
          for (final line in text.split('\n'))
            if (line.split('\t') case [final kind, ...final each] when each.isNotEmpty)
              RuleSuggestion(kind, [for (final a in each) Anchor.parseList(a)]),
        ];
      });

  /// The part of [id] nearest [at]: a point of it or, with [curve], a line, circle, arc or
  /// ellipse. Throws if it has none.
  Anchor nearestPart(int id, Point2 at, {bool curve = false}) => Anchor(
      id,
      core.readString((buf, cap, len) =>
          core.raw.ac_document_nearest_part(handle, id, at.x, at.y, curve ? 1 : 0, buf, cap, len)));

  /// Where a point of [anchor]'s entity is. Throws if the anchor isn't a point.
  Point2 anchorPoint(Anchor anchor) => using((arena) {
        final x = arena<Double>(), y = arena<Double>();
        core.check(core.raw.ac_document_anchor_point(
            handle, anchor.id, anchor.part.toNativeUtf8(allocator: arena).cast(), x, y));
        return Point2(x.value, y.value);
      });

  /// Works out the state of the constraints on a worker thread.
  AiocadJob<RuleState> ruleState() => AiocadJob.start(
        core,
        (cb, out) => core.raw.ac_job_rule_state(handle, cb, nullptr, out),
        (core, job) => RuleState.fromJson(core.readString((b, c, l) => core.raw.ac_job_report(job, b, c, l))),
      );
}
