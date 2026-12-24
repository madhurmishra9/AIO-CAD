// SPDX-License-Identifier: GPL-3.0-or-later
// Constraints on screen: symbols, the glyphs over the drawing, and the state chip.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../ui/gestures.dart' show tapSize;
import '../model/session.dart';
import 'dim_tools.dart';
import 'draft_controller.dart';
import 'rule_monitor.dart';

/// The name of a constraint kind.
String ruleLabel(AppLocalizations l, String kind) => switch (kind) {
  'coincident' => l.ruleCoincident,
  'point_on_curve' => l.rulePointOnCurve,
  'midpoint' => l.ruleMidpoint,
  'horizontal' => l.ruleHorizontal,
  'vertical' => l.ruleVertical,
  'parallel' => l.ruleParallel,
  'perpendicular' => l.rulePerpendicular,
  'tangent' => l.ruleTangent,
  'equal' => l.ruleEqual,
  'concentric' => l.ruleConcentric,
  'symmetric' => l.ruleSymmetric,
  'fixed' => l.ruleFixed,
  'projected' => l.ruleProjected,
  _ => kind,
};

/// Entity types that hold objects in place and have a glyph: constraints, and what keeps a curve of
/// a sketch on an edge of the part.
bool isRule(String type) => type == 'constraint' || type == 'projection';

/// The kind of such an entity, as in glyphs.
String ruleKind(AiocadDocument doc, int id) =>
    doc.entityType(id) == 'projection' ? 'projected' : doc.getString(id, 'kind');

/// The name of a driving dimension that fits a selection.
String dimensionLabel(AppLocalizations l, String kind) => switch (kind) {
  'length' => l.propLength,
  'distance' => l.optionDistance,
  'angle' => l.optionAngle,
  'radius' => l.toolDimRadius,
  'diameter' => l.toolDimDiameter,
  _ => kind,
};

/// The usual symbol of a constraint kind, drawn in the current icon colour and size.
class RuleSymbol extends StatelessWidget {
  const RuleSymbol(this.kind, {super.key, this.size = 18, this.colour});

  final String kind;
  final double size;
  final Color? colour;

  @override
  Widget build(BuildContext context) => CustomPaint(
    size: Size.square(size),
    painter: _SymbolPainter(kind, colour ?? IconTheme.of(context).color ?? Theme.of(context).colorScheme.onSurface),
  );
}

class _SymbolPainter extends CustomPainter {
  _SymbolPainter(this.kind, this.colour);
  final String kind;
  final Color colour;

  @override
  void paint(Canvas canvas, Size size) {
    // On a 16 by 16 grid.
    canvas.scale(size.width / 16, size.height / 16);
    final line = Paint()
      ..color = colour
      ..style = PaintingStyle.stroke
      ..strokeCap = StrokeCap.round
      ..strokeWidth = 1.6;
    final fill = Paint()..color = colour;
    void seg(double x0, double y0, double x1, double y1) => canvas.drawLine(Offset(x0, y0), Offset(x1, y1), line);
    void dot(double x, double y, [double r = 2]) => canvas.drawCircle(Offset(x, y), r, fill);
    void ring(double x, double y, double r) => canvas.drawCircle(Offset(x, y), r, line);
    switch (kind) {
      case 'coincident':
        seg(8, 8, 14, 3);
        seg(8, 8, 3, 14);
        dot(8, 8, 2.6);
      case 'point_on_curve':
        canvas.drawArc(const Rect.fromLTWH(1, 4, 18, 18), math.pi, math.pi / 2 + 0.3, false, line);
        dot(4, 7.5, 2.6);
      case 'midpoint':
        seg(2, 12, 14, 12);
        canvas.drawPath(
          Path()
            ..moveTo(8, 4)
            ..lineTo(11.5, 10)
            ..lineTo(4.5, 10)
            ..close(),
          fill,
        );
      case 'horizontal':
        seg(2, 8, 14, 8);
        dot(2.5, 8);
        dot(13.5, 8);
      case 'vertical':
        seg(8, 2, 8, 14);
        dot(8, 2.5);
        dot(8, 13.5);
      case 'parallel':
        seg(3, 13, 8, 3);
        seg(8, 13, 13, 3);
      case 'perpendicular':
        seg(2.5, 13, 13.5, 13);
        seg(8, 13, 8, 3);
      case 'tangent':
        ring(8, 9.5, 4);
        seg(2, 4.5, 14, 4.5);
      case 'equal':
        seg(3, 5.5, 13, 5.5);
        seg(3, 10.5, 13, 10.5);
      case 'concentric':
        ring(8, 8, 6);
        ring(8, 8, 2.6);
      case 'symmetric':
        seg(8, 2, 8, 14);
        dot(3, 8);
        dot(13, 8);
      case 'projected':
        seg(2, 5, 9, 2);
        seg(9, 2, 14, 5);
        seg(8, 6, 8, 12);
        canvas.drawPath(
          Path()
            ..moveTo(8, 14.5)
            ..lineTo(5, 10)
            ..lineTo(11, 10)
            ..close(),
          fill,
        );
      case 'open':
        canvas.drawPath(
          Path()
            ..moveTo(14, 7)
            ..lineTo(14, 14)
            ..lineTo(2, 14)
            ..lineTo(2, 2)
            ..lineTo(8, 2),
          line,
        );
        dot(8, 2);
        dot(14, 7);
      case 'driving':
        seg(1.5, 4, 1.5, 12);
        seg(14.5, 4, 14.5, 12);
        seg(1.5, 8, 14.5, 8);
        dot(8, 8, 2.8);
      case 'fixed':
        canvas.drawRRect(RRect.fromLTRBR(3, 7, 13, 14, const Radius.circular(1.5)), fill);
        canvas.drawArc(const Rect.fromLTWH(5, 2, 6, 9), math.pi, math.pi, false, line);
      default:
        ring(8, 8, 5);
    }
  }

  @override
  bool shouldRepaint(_SymbolPainter old) => old.kind != kind || old.colour != colour;
}

/// What a constraint is on, for screen readers and menus: "Parallel: line 12, line 14".
String describeRule(AppLocalizations l, AiocadDocument doc, int rule, String Function(String type) typeName) {
  if (doc.entityType(rule) == 'hatch') return l.hatchOpen;
  final on = {
    for (final a in doc.getAnchors(rule, 'anchors'))
      switch (a.part) {
        'origin' => l.partOrigin,
        'xaxis' => l.partXAxis,
        'yaxis' => l.partYAxis,
        _ => l.ruleObject(typeName(doc.entityType(a.id)), a.id),
      },
  }.join(', ');
  final what = doc.entityType(rule) == 'dimension'
      ? l.ruleDriving(doc.dimensionText(rule).text)
      : ruleLabel(l, ruleKind(doc, rule));
  return l.ruleOn(what, on);
}

/// Glyphs that are drawn as one because they would overlap.
final class GlyphCluster {
  GlyphCluster(this.at);

  /// Screen position (logical pixels).
  final Offset at;
  final glyphs = <RuleGlyph>[];
}

/// The glyphs inside `size`, grouped where they are closer than `spacing`.
List<GlyphCluster> clusterGlyphs(List<RuleGlyph> glyphs, View2D view, Size size, {double spacing = 26}) {
  final cells = <(int, int), GlyphCluster>{};
  final out = <GlyphCluster>[];
  final bounds = (Offset.zero & size).inflate(spacing);
  for (final g in glyphs) {
    final p = view.worldToScreen(g.at);
    if (!bounds.contains(p)) continue;
    final cx = (p.dx / spacing).floor(), cy = (p.dy / spacing).floor();
    GlyphCluster? near;
    for (var i = -1; i <= 1 && near == null; ++i) {
      for (var j = -1; j <= 1 && near == null; ++j) {
        final c = cells[(cx + i, cy + j)];
        if (c != null && (c.at - p).distance < spacing) near = c;
      }
    }
    if (near == null) {
      near = GlyphCluster(p);
      out.add(near);
      cells[(cx, cy)] = near;
    }
    if (!near.glyphs.any((o) => o.rule == g.rule)) near.glyphs.add(g);
  }
  return out;
}

/// The constraint glyphs over the drawing, at a constant size. Tapping one selects its
/// constraint (Delete then removes it); a group opens a list first.
class ConstraintGlyphs extends StatelessWidget {
  const ConstraintGlyphs({
    super.key,
    required this.draft,
    required this.monitor,
    required this.viewport,
    required this.session,
    required this.typeName,
  });

  final DraftController draft;
  final RuleMonitor monitor;
  final AiocadViewportController viewport;
  final DocumentSession session;
  final String Function(String type) typeName;

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([monitor, viewport.view2d, session, draft]),
      builder: (context, _) {
        if (!monitor.shown || monitor.state.glyphs.isEmpty) return const SizedBox.shrink();
        return LayoutBuilder(
          builder: (context, box) {
            final doc = session.document;
            final glyphs = [
              for (final g in monitor.state.glyphs)
                if (doc.exists(g.rule)) g,
            ];
            final clusters = clusterGlyphs(glyphs, viewport.view2d.value, box.biggest);
            return IgnorePointer(
              ignoring: draft.tool != null || draft.hotGrip != null || draft.box != null,
              child: Stack(
                children: [
                  for (final c in clusters)
                    Positioned(
                      // Above and to the right of the place, clear of its grip.
                      left: c.at.dx + 4,
                      top: c.at.dy - 32,
                      child: _Glyph(cluster: c, monitor: monitor, draft: draft, session: session, typeName: typeName),
                    ),
                ],
              ),
            );
          },
        );
      },
    );
  }
}

class _Glyph extends StatelessWidget {
  const _Glyph({
    required this.cluster,
    required this.monitor,
    required this.draft,
    required this.session,
    required this.typeName,
  });

  final GlyphCluster cluster;
  final RuleMonitor monitor;
  final DraftController draft;
  final DocumentSession session;
  final String Function(String type) typeName;

  Future<void> _tap(BuildContext context) async {
    final rules = [for (final g in cluster.glyphs) g.rule];
    if (rules.length == 1) {
      draft.select([rules.single]);
      return;
    }
    final l = AppLocalizations.of(context);
    final box = context.findRenderObject()! as RenderBox;
    final overlay = Overlay.of(context).context.findRenderObject()! as RenderBox;
    final picked = await showMenu<int>(
      context: context,
      position: RelativeRect.fromRect(
        box.localToGlobal(Offset.zero, ancestor: overlay) & box.size,
        Offset.zero & overlay.size,
      ),
      items: [
        for (final g in cluster.glyphs)
          if (session.document.exists(g.rule))
            PopupMenuItem(
              key: Key('glyphMenu-${g.rule}'),
              value: g.rule,
              child: Row(
                children: [
                  RuleSymbol(g.kind),
                  const SizedBox(width: 12),
                  Flexible(child: Text(describeRule(l, session.document, g.rule, typeName))),
                ],
              ),
            ),
      ],
    );
    if (picked != null && session.document.exists(picked)) draft.select([picked]);
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final rules = [for (final g in cluster.glyphs) g.rule];
    final n = rules.length;
    final selected = rules.any(session.selection.contains);
    final bad =
        cluster.glyphs.any((g) => g.kind == 'open') ||
        rules.any((r) => monitor.state.broken.contains(r) || draft.refusedBy.contains(r));
    final colour = bad
        ? const Color(conflictColour)
        : selected
        ? theme.colorScheme.primary
        : theme.colorScheme.onSurface;
    final label = n == 1 ? describeRule(l, session.document, rules.single, typeName) : l.ruleGroup(n);
    return Semantics(
      button: true,
      selected: selected,
      label: label,
      excludeSemantics: true,
      onTap: () => _tap(context),
      child: Tooltip(
        message: label,
        excludeFromSemantics: true,
        child: GestureDetector(
          key: Key('glyph-${rules.first}'),
          behavior: HitTestBehavior.opaque,
          onTap: () => _tap(context),
          child: Padding(
            padding: const EdgeInsets.all(3),
            child: Container(
              height: 22,
              padding: const EdgeInsets.symmetric(horizontal: 3),
              decoration: BoxDecoration(
                color: theme.colorScheme.surface.withValues(alpha: 0.92),
                borderRadius: BorderRadius.circular(4),
                border: Border.all(color: colour.withValues(alpha: selected || bad ? 1 : 0.35), width: selected ? 2 : 1),
              ),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  RuleSymbol(cluster.glyphs.first.kind, size: 14, colour: colour),
                  if (n > 1)
                    Padding(
                      padding: const EdgeInsets.only(left: 2),
                      child: Text('$n', style: theme.textTheme.labelSmall?.copyWith(color: colour)),
                    ),
                ],
              ),
            ),
          ),
        ),
      ),
    );
  }
}

/// `DOF 3`, `Fully constrained` or `Conflict`, with a button to hide glyphs and colours. Tapping
/// it selects what can still move, or what is in conflict. Nothing without constraints.
class ConstraintStateChip extends StatelessWidget {
  const ConstraintStateChip({super.key, required this.monitor, required this.draft});

  final RuleMonitor monitor;
  final DraftController draft;

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([monitor, draft]),
      builder: (context, _) {
        final s = monitor.state;
        if (!monitor.active) return const SizedBox.shrink();
        final l = AppLocalizations.of(context);
        final theme = Theme.of(context);
        final (colour, icon, label, tip, ids) = s.conflict.isNotEmpty
            ? (conflictColour, Icons.error_outline, l.rulesConflict, l.rulesConflictTip, s.conflict)
            : s.skipped > 0
            ? (freeColour, Icons.help_outline, l.rulesTooLarge, l.rulesTooLargeTip, const <int>{})
            : s.dof == 0 && s.free.isEmpty
            ? (fullColour, Icons.check_circle_outline, l.rulesFull, l.rulesFullTip, const <int>{})
            : (freeColour, Icons.open_with, l.rulesDof(s.dof), l.rulesDofTip(s.dof), s.free);
        // Fit view can put a corner of the drawing under it: a tool's clicks go through.
        final through = draft.tool != null || draft.hotGrip != null || draft.box != null;
        final chip = Material(
          color: theme.colorScheme.surfaceContainerHigh,
          elevation: 1,
          borderRadius: BorderRadius.circular(16),
          clipBehavior: Clip.antiAlias,
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Tooltip(
                message: tip,
                child: InkWell(
                  key: const Key('rulesChip'),
                  onTap: ids.isEmpty ? null : () => draft.select(ids.toList()..sort()),
                  child: Container(
                    constraints: BoxConstraints(minHeight: tapSize(context) - 8 > 32 ? 48 : 32),
                    padding: const EdgeInsets.fromLTRB(10, 6, 6, 6),
                    child: Row(
                      children: [
                        Icon(icon, size: 18, color: Color(colour)),
                        const SizedBox(width: 6),
                        Text(label, key: const Key('rulesState'), style: theme.textTheme.labelLarge),
                      ],
                    ),
                  ),
                ),
              ),
              IconButton(
                key: const Key('rulesShown'),
                tooltip: monitor.shown ? l.rulesHide : l.rulesShow,
                iconSize: 18,
                icon: Icon(monitor.shown ? Icons.visibility_outlined : Icons.visibility_off_outlined),
                onPressed: () => monitor.shown = !monitor.shown,
              ),
            ],
          ),
        );
        return IgnorePointer(
          ignoring: through,
          child: Opacity(opacity: through ? 0.6 : 1, child: chip),
        );
      },
    );
  }
}

/// Chips on one line. They scroll sideways when they don't fit, and a mouse can drag them too.
class ChipRow extends StatelessWidget {
  const ChipRow({super.key, required this.children});

  final List<Widget> children;

  @override
  Widget build(BuildContext context) => ScrollConfiguration(
    behavior: ScrollConfiguration.of(context).copyWith(dragDevices: PointerDeviceKind.values.toSet()),
    child: SingleChildScrollView(
      scrollDirection: Axis.horizontal,
      child: Row(mainAxisSize: MainAxisSize.min, children: children),
    ),
  );
}

/// With something selected and no tool running: the constraints that fit it, as chips. For a
/// selected constraint: its objects, and Delete.
class ConstrainBar extends StatelessWidget {
  const ConstrainBar({super.key, required this.draft});

  final DraftController draft;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final rule = draft.selectedRule;
    Widget chip(Key key, Widget avatar, String label, VoidCallback onPressed) => Padding(
      padding: const EdgeInsets.only(left: 4),
      child: ActionChip(
        key: key,
        avatar: avatar,
        label: Text(label),
        onPressed: onPressed,
      ),
    );
    return ChipRow(
      children: [
          if (rule != null) ...[
            chip(const Key('ruleObjects'), const Icon(Icons.select_all, size: 18), l.ruleSelectObjects, draft.selectRuleObjects),
            chip(const Key('ruleDelete'), const Icon(Icons.delete_outline, size: 18), l.delete, draft.deleteRule),
          ] else ...[
            for (final o in draft.dimensions)
              chip(
                Key('constrain-${o.kind}'),
                const RuleSymbol('driving'),
                dimensionLabel(l, o.kind),
                () => draft.run(o.tool(draft.host)),
              ),
            for (final s in draft.suggestions)
              chip(Key('constrain-${s.kind}'), RuleSymbol(s.kind), ruleLabel(l, s.kind), () => draft.constrain(s)),
          ],
          if (draft.selectedDimension case final id?)
            chip(
              const Key('dimensionSize'),
              const RuleSymbol('driving'),
              l.dimSetSize,
              () => draft.run(DimSizeTool(draft.host, id)),
            ),
      ],
    );
  }
}
