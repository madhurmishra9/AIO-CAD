// SPDX-License-Identifier: GPL-3.0-or-later
// The sizes of what is selected in the 3D view, and the list of all that is at a point of it.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import 'part_controller.dart';

/// The sizes in words, the most telling first. [count]: how many things were measured.
List<String> measurementLines(AppLocalizations l, PartMeasurement m, String unit, int count) {
  String length(double mm) => '${formatLength(mm, unit)} ${unitSuffix(unit)}'.trim();
  final several = count > 1;
  return [
    if (m.distance case final v?) l.solidDistance(length(v)),
    if (m.axes case final v?) l.solidAxes(length(v)),
    if (m.angle case final v?) l.solidAngle(formatDegrees(v)),
    if (m.radius case final v?) l.solidRadius(length(v)),
    if (m.length case final v?) several ? l.solidTotalLength(length(v)) : l.solidLength(length(v)),
    if (m.volume case final v?)
      several ? l.solidTotalVolume(formatVolume(v, unit)) : l.solidVolume(formatVolume(v, unit)),
    if (m.mass case final v?) several ? l.solidTotalMass(formatMass(v, unit)) : l.solidMass(formatMass(v, unit)),
    if (m.area case final v?) several ? l.solidTotalArea(formatArea(v, unit)) : l.solidArea(formatArea(v, unit)),
    if (m.size case final v?)
      l.solidSize('${[v.x, v.y, v.z].map((x) => formatLength(x, unit)).join(' × ')} ${unitSuffix(unit)}'.trim()),
    if (m.centre case final v?)
      (m.mass == null ? l.solidCentre : l.solidMassCentre)(
        [v.x, v.y, v.z].map((x) => formatLength(x, unit)).join(', '),
      ),
  ];
}

class MeasureReadout extends StatelessWidget {
  const MeasureReadout({super.key, required this.part});

  final PartController part;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return ListenableBuilder(
      listenable: Listenable.merge([part, part.editor, part.session]),
      builder: (context, _) {
        final s = part.session;
        final m = part.measurement;
        if (m == null || part.editor.active || s.document.isDisposed) return const SizedBox();
        final count = part.shapes.isNotEmpty ? part.shapes.length : s.selection.length;
        final lines = measurementLines(l, m, s.units, count);
        if (lines.isEmpty) return const SizedBox();
        return Card(
          key: const Key('measurement'),
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
            child: Text(lines.join('\n')),
          ),
        );
      },
    );
  }
}

/// Where the shortest distance between two things is.
class MeasureLine extends StatelessWidget {
  const MeasureLine({super.key, required this.part});

  final PartController part;

  @override
  Widget build(BuildContext context) {
    final colour = Theme.of(context).colorScheme.primary;
    return IgnorePointer(
      child: ListenableBuilder(
        listenable: Listenable.merge([part, part.editor, part.viewport.view3d]),
        builder: (context, _) {
          final m = part.measurement;
          final camera = part.viewport.view3d.value;
          if (m == null || camera == null || part.editor.active) return const SizedBox();
          final (from, to) = (m.from, m.to);
          if (from == null || to == null || !((m.distance ?? 0) > 1e-9)) return const SizedBox();
          final a = camera.project(from), b = camera.project(to);
          if (a == null || b == null) return const SizedBox();
          return CustomPaint(key: const Key('measureLine'), painter: _LinePainter(a, b, colour));
        },
      ),
    );
  }
}

class _LinePainter extends CustomPainter {
  const _LinePainter(this.a, this.b, this.colour);

  final Offset a, b;
  final Color colour;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.clipRect(Offset.zero & size);
    // White around it, so that it shows on any colour.
    for (final (paint, dot) in [
      (Paint()..color = Colors.white..strokeWidth = 5, 5.5),
      (Paint()..color = colour..strokeWidth = 2, 4.0),
    ]) {
      canvas
        ..drawLine(a, b, paint)
        ..drawCircle(a, dot, paint)
        ..drawCircle(b, dot, paint);
    }
  }

  @override
  bool shouldRepaint(_LinePainter old) => old.a != a || old.b != b || old.colour != colour;
}

String _shapeName(AppLocalizations l, DocumentSession s, ShapeRef r) {
  final name = s.nameOf(r.of);
  return switch (r.kind) {
    'face' => l.shapeOf(l.shapeFace, name),
    'edge' => l.shapeOf(l.shapeEdge, name),
    'area' => l.shapeOf(l.shapeArea, name),
    'body' => name,
    _ => l.shapeOf(l.shapeCurve, name),
  };
}

IconData _shapeIcon(String kind) => switch (kind) {
  'face' || 'area' => Icons.square,
  'edge' || 'curve' => Icons.show_chart,
  _ => Icons.view_in_ar,
};

/// A menu for a point of the view: all that is there, also what lies behind (the one chosen is selected),
/// hiding the body in front, and what is always there.
Future<void> selectFromList(BuildContext context, PartController part, Offset at, Offset global, double radius) async {
  if (part.grab != null) return; // a feature takes what is tapped
  final refs = part.allAt(at, radius: radius);
  // Faces come from front to back.
  final front = refs.where((r) => r.kind == 'face').firstOrNull;
  final l = AppLocalizations.of(context);
  final overlay = Overlay.of(context).context.findRenderObject()! as RenderBox;
  final s = part.session, doc = s.document;
  final body = front != null && doc.entityType(front.of) == 'body' ? front.of : null;
  final chosen = await showMenu<Object>(
    context: context,
    position: RelativeRect.fromRect(overlay.globalToLocal(global) & Size.zero, Offset.zero & overlay.size),
    items: [
      if (refs.isNotEmpty) PopupMenuItem(enabled: false, height: 32, child: Text(l.selectHere)),
      for (final (i, r) in refs.indexed)
        PopupMenuItem(
          key: Key('here-$i'),
          value: r,
          child: MouseRegion(
            onEnter: (_) => part.peeked = r,
            onExit: (_) => part.peeked = null,
            child: Row(
              children: [
                Icon(_shapeIcon(r.kind), size: 18),
                const SizedBox(width: 12),
                Flexible(
                  child: Text(
                    r.kind == 'face' && r != front
                        ? l.shapeBehind(_shapeName(l, part.session, r))
                        : _shapeName(l, part.session, r),
                  ),
                ),
              ],
            ),
          ),
        ),
      if (refs.isNotEmpty) const PopupMenuDivider(),
      if (body != null)
        PopupMenuItem<VoidCallback>(
          key: const Key('here-hide'),
          value: () => s.edit(l.opHide(s.nameOf(body)), () => doc.setBool(body, 'visible', false)),
          child: Text(l.hideBody(s.nameOf(body))),
        ),
      if (doc.canUndo) PopupMenuItem<VoidCallback>(key: const Key('here-undo'), value: s.undo, child: Text(l.undoWhat(doc.undoLabel))),
      if (doc.canRedo) PopupMenuItem<VoidCallback>(key: const Key('here-redo'), value: s.redo, child: Text(l.redoWhat(doc.redoLabel))),
      PopupMenuItem<VoidCallback>(key: const Key('here-fit'), value: part.viewport.fitAll, child: Text(l.fitView)),
    ],
  );
  part.peeked = null;
  if (chosen is ShapeRef) part.selectAt(chosen, add: part.several);
  if (chosen is VoidCallback) chosen();
}
