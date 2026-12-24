// SPDX-License-Identifier: GPL-3.0-or-later
// The features in the 3D view: what can be made of the selection, the bar while a feature is made
// or changed, and the handle its size is dragged by.
import 'dart:async';
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show DragStartBehavior;
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/units.dart';
import '../ui/dialogs.dart';
import '../ui/draft_panels.dart' show NumberPropField;
import 'feature_editor.dart';
import 'part_controller.dart';
import 'step_fields.dart' show stepLabel;

IconData featureIcon(FeatureKind kind) => switch (kind) {
  FeatureKind.extrude => Icons.expand,
  FeatureKind.revolve => Icons.rotate_right,
  FeatureKind.fillet => Icons.rounded_corner,
  FeatureKind.chamfer => Icons.change_history,
  FeatureKind.shell => Icons.check_box_outline_blank,
  FeatureKind.combine => Icons.join_full,
};

/// Buttons for what fits the selection.
class FeatureOffers extends StatelessWidget {
  const FeatureOffers({super.key, required this.part});

  final PartController part;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return ListenableBuilder(
      listenable: Listenable.merge([part, part.editor, part.session]),
      builder: (context, _) {
        final s = part.session;
        if (part.editor.active || s.document.isDisposed) return const SizedBox();
        return Wrap(
          spacing: 8,
          runSpacing: 4,
          children: [
            for (final o in featureOffers(s.document, s.selection, part.shapes))
              ActionChip(
                key: Key('offer-${o.kind.name}'),
                avatar: Icon(featureIcon(o.kind)),
                label: Text(stepLabel(l, o.kind.name)),
                onPressed: () {
                  try {
                    part.editor.start(o, l.opAddFeature(stepLabel(l, o.kind.name)));
                  } on Object catch (e) {
                    showError(context, e);
                  }
                },
              ),
          ],
        );
      },
    );
  }
}

/// The choices and sizes of the feature being made or changed.
class FeatureBar extends StatefulWidget {
  const FeatureBar({super.key, required this.part, this.maxHeight = double.infinity});

  final PartController part;

  /// It scrolls if it needs more than this, or more than its share of the screen.
  final double maxHeight;

  @override
  State<FeatureBar> createState() => _FeatureBarState();
}

class _FeatureBarState extends State<FeatureBar> {
  FeatureEditor get _editor => widget.part.editor;

  /// The last text typed was refused; its field says why.
  bool _refused = false;

  void _done() {
    // What is still being typed counts. A field takes it when it loses the focus, a moment later.
    _refused = false;
    FocusManager.instance.primaryFocus?.unfocus();
    scheduleMicrotask(() {
      if (mounted && !_refused) _editor.done();
    });
  }

  void _change(void Function() set) {
    if (!_editor.active) return;
    try {
      _editor.change(set);
    } on Object {
      _refused = true;
      rethrow;
    }
  }

  void _try(void Function() change) {
    try {
      change();
    } on Object catch (e) {
      showError(context, e);
    }
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([_editor, widget.part]),
    builder: (context, _) => _editor.active ? _bar(context) : const SizedBox(),
  );

  Widget _bar(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final e = _editor;
    final s = e.session;
    final step = e.step;
    final message = switch (e.problem) {
      PickProblem.ownShape => l.featureOwnShape,
      null => widget.part.state.step(step)?.message ?? '',
    };
    return Material(
      key: const Key('featureBar'),
      color: theme.colorScheme.surfaceContainer,
      child: ConstrainedBox(
        constraints: BoxConstraints(maxHeight: math.min(widget.maxHeight, MediaQuery.sizeOf(context).height * 0.45)),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 8, 0),
              child: Row(
                children: [
                  Expanded(
                    child: Text(s.nameOf(step), overflow: TextOverflow.ellipsis, style: theme.textTheme.titleSmall),
                  ),
                  TextButton(key: const Key('featureCancel'), onPressed: () => _try(e.cancel), child: Text(l.cancel)),
                  const SizedBox(width: 8),
                  FilledButton(key: const Key('featureDone'), onPressed: _done, child: Text(l.featureDone)),
                ],
              ),
            ),
            if (message.isNotEmpty)
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 0),
                child: Text(
                  message,
                  key: const Key('featureMessage'),
                  style: theme.textTheme.bodySmall?.copyWith(color: theme.colorScheme.error),
                ),
              ),
            Flexible(
              child: SingleChildScrollView(
                padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
                child: Wrap(
                  spacing: 12,
                  runSpacing: 12,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: _fields(l),
                ),
              ),
            ),
          ],
        ),
      ),
    );
  }

  Widget _number(String prop, String label, [ExprExpect expect = ExprExpect.length]) => SizedBox(
    width: 150,
    child: NumberPropField(
      session: _editor.session,
      id: _editor.step,
      prop: prop,
      label: label,
      expect: expect,
      change: _change,
    ),
  );

  Widget _toggle(String prop, String label) {
    final e = _editor, doc = e.session.document;
    return FilterChip(
      key: Key('feature-$prop'),
      label: Text(label),
      selected: doc.getBool(e.step, prop),
      onSelected: (on) => _try(() => e.change(() => doc.setBool(e.step, prop, on))),
    );
  }

  Widget _choice<T>(String name, String label, T value, List<(T, String)> all, void Function(T) onChanged) => SizedBox(
    width: 170,
    child: DropdownButtonFormField<T>(
      // Made anew when the value changes from elsewhere: a drag past zero, a tap on the part.
      key: ValueKey(('feature', name, value)),
      isExpanded: true,
      initialValue: all.any((o) => o.$1 == value) ? value : null,
      decoration: InputDecoration(labelText: label),
      items: [
        for (final (v, text) in all)
          DropdownMenuItem(
            value: v,
            child: Text(text, key: Key('feature-$name-$v'), overflow: TextOverflow.ellipsis),
          ),
      ],
      onChanged: (v) {
        if (v != null && v != value) _try(() => onChanged(v));
      },
    ),
  );

  Widget _result(AppLocalizations l, List<String> results, bool hasTargets) {
    final e = _editor;
    return _choice<String>(
      'result',
      l.propResult,
      e.session.document.getString(e.step, 'result'),
      [
        for (final r in results)
          if (r == 'new' || hasTargets)
            (r, switch (r) { 'new' => l.resultNew, 'add' => l.resultAdd, 'cut' => l.resultCut, _ => l.resultKeep }),
      ],
      e.type == 'combine'
          ? (r) => e.change(() => e.session.document.setString(e.step, 'result', r))
          : e.setResult,
    );
  }

  Widget _body(String prop, String label, List<int> bodies) {
    final e = _editor, doc = e.session.document;
    return _choice(
      prop,
      label,
      doc.getRef(e.step, prop).id,
      [for (final b in bodies) (b, e.session.nameOf(b))],
      (b) => e.change(() => doc.setRef(e.step, prop, EntityRef(b))),
    );
  }

  /// The edges, faces or areas it works on, each to be let go of. The view shows which they are.
  List<Widget> _references(AppLocalizations l) {
    final e = _editor;
    final refs = e.references;
    final areas = e.type == 'extrude' || e.type == 'revolve';
    if (areas && refs.isEmpty) return [Chip(label: Text(l.featureAllAreas))];
    return [
      for (final (i, r) in refs.indexed)
        InputChip(
          key: Key('feature-ref-$i'),
          label: Text(switch (r.kind) {
            'edge' => l.featureEdge(i + 1),
            'face' => l.featureFace(i + 1),
            _ => l.featureArea(i + 1),
          }),
          onDeleted: refs.length == 1 && !areas ? null : () => _try(() => e.drop(r)),
        ),
      if (areas) ActionChip(key: const Key('featureAllAreas'), label: Text(l.featureAllAreas), onPressed: () => _try(e.allAreas)),
    ];
  }

  Widget _hint(String text) => Text(text, style: Theme.of(context).textTheme.bodySmall);

  List<Widget> _fields(AppLocalizations l) {
    final e = _editor, doc = e.session.document, step = e.step, type = e.type;
    final targets = e.targets;
    switch (type) {
      case 'extrude' || 'revolve':
        final fresh = doc.getString(step, 'result') == 'new';
        return [
          if (type == 'extrude') ...[
            _choice('extent', l.propExtent, e.extent, [
              ('length', l.extentLength),
              ('symmetric', l.extentSymmetric),
              if (!fresh) ('through', l.extentThrough),
              if (targets.isNotEmpty) ('to_face', l.extentToFace),
            ], (v) => e.extent = v),
            if (const ['length', 'symmetric'].contains(e.extent)) _number('length', l.propExtrudeLength),
            if (e.wantsTarget) _hint(l.featurePickTarget),
          ] else ...[
            _choice('axis', l.propAxis, _axis(doc, step), [
              ('x', l.partXAxis),
              ('y', l.partYAxis),
              for (final line in e.axisLines) ('$line', e.session.nameOf(line)),
            ], (v) => v == 'x' || v == 'y' ? e.setAxis(v) : e.setAxis('line', int.parse(v))),
            _number('angle', l.propAngle, ExprExpect.angle),
            _toggle('symmetric', l.extentSymmetric),
          ],
          _toggle('reverse', l.propReverse),
          _result(l, const ['new', 'add', 'cut', 'keep'], targets.isNotEmpty),
          if (!fresh) _body('body', l.typeBody, targets),
          ..._references(l),
        ];
      case 'fillet':
        return [_number('radius', l.propRadius), ..._references(l), _hint(l.featurePickEdges)];
      case 'chamfer':
        return [_number('distance', l.propDistance), ..._references(l), _hint(l.featurePickEdges)];
      case 'shell':
        return [_number('thickness', l.propThickness), ..._references(l), _hint(l.featurePickFaces)];
      case 'combine':
        final body = doc.getRef(step, 'body').id, tool = doc.getRef(step, 'tool').id;
        return [
          _result(l, const ['add', 'cut', 'keep'], true),
          _body('body', l.typeBody, [for (final b in targets) if (b != tool) b]),
          _body('tool', l.propTool, [for (final b in targets) if (b != body) b]),
          _toggle('keep_tool', l.propKeepTool),
        ];
      default:
        return const [];
    }
  }

  static String _axis(AiocadDocument doc, int step) {
    final axis = doc.getString(step, 'axis');
    return axis == 'line' ? '${doc.getRef(step, 'axis_line').id}' : axis;
  }
}

/// The feature's main size, to be dragged in the view.
class FeatureHandle extends StatelessWidget {
  const FeatureHandle({super.key, required this.part});

  final PartController part;

  static const _size = 44.0;

  /// The handle stands off the solid, so that it doesn't cover what it changes.
  static const _aside = 26.0;

  @override
  Widget build(BuildContext context) {
    final e = part.editor;
    return ListenableBuilder(
      listenable: Listenable.merge([e, part.viewport.view3d]),
      builder: (context, _) {
        final h = e.active ? e.handle : null;
        final camera = part.viewport.view3d.value;
        if (h == null || camera == null) return const SizedBox();
        final value = e.handleValue;
        final p = camera.project(h.at(value));
        // Which way it grows on the screen; for a length it may point at the eye.
        final further = camera.project(h.at(value + (h.angle ? 1 : _reach(camera, h, value))));
        if (p == null) return const SizedBox();
        final way = (further ?? p) - p;
        final to = way.distance < 0.5 ? const Offset(0, -1) : way / way.distance;
        final aside = to * _aside;
        final at = p + aside;
        final scheme = Theme.of(context).colorScheme;
        return Stack(
          children: [
            Positioned(
              left: at.dx - _size / 2,
              top: at.dy - _size / 2,
              child: GestureDetector(
                key: const Key('featureHandle'),
                behavior: HitTestBehavior.opaque,
                dragStartBehavior: DragStartBehavior.down,
                onPanStart: (d) => e.beginDrag(_inPane(context, d.globalPosition) - aside),
                onPanUpdate: (d) => e.dragTo(_inPane(context, d.globalPosition) - aside),
                onPanEnd: (_) => e.endDrag(),
                onPanCancel: e.endDrag,
                child: SizedBox.square(
                  dimension: _size,
                  child: Center(
                    child: Container(
                      width: 28,
                      height: 28,
                      decoration: BoxDecoration(
                        color: scheme.primary,
                        shape: BoxShape.circle,
                        border: Border.all(color: scheme.onPrimary, width: 2),
                      ),
                      child: Transform.rotate(
                        angle: math.atan2(to.dy, to.dx) + math.pi / 2,
                        child: Icon(Icons.arrow_upward, size: 18, color: scheme.onPrimary),
                      ),
                    ),
                  ),
                ),
              ),
            ),
            Positioned(
              left: at.dx + _size / 2,
              top: at.dy - 14,
              child: IgnorePointer(
                child: Material(
                  color: scheme.inverseSurface,
                  borderRadius: BorderRadius.circular(6),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
                    child: Text(
                      h.angle ? formatDegrees(value) : '${formatLength(value, e.session.units)} ${unitSuffix(e.session.units)}'.trim(),
                      key: const Key('featureHandleValue'),
                      style: TextStyle(color: scheme.onInverseSurface),
                    ),
                  ),
                ),
              ),
            ),
          ],
        );
      },
    );
  }

  static Offset _inPane(BuildContext context, Offset global) =>
      (context.findRenderObject()! as RenderBox).globalToLocal(global);

  /// A length that shows as some pixels, for the direction on the screen.
  static double _reach(Camera3D camera, PartHandle h, double value) {
    final a = camera.project(h.at(value)), b = camera.project(h.at(value + 0.01));
    if (a == null || b == null) return 1;
    final d = (b - a).distance;
    return d < 1e-9 ? 1 : 0.01 * math.min(10 / d, 1e6);
  }
}
