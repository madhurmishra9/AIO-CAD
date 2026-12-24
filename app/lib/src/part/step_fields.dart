// SPDX-License-Identifier: GPL-3.0-or-later
// The numbers of a part's steps as fields: a sketch's place and driving dimensions, a feature's
// sizes. All of them take expressions and variables (ADR-018).
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../ui/dialogs.dart';
import '../ui/draft_panels.dart' show NumberPropField;

String stepLabel(AppLocalizations l, String type) => switch (type) {
  'body' => l.typeBody,
  'sketch' => l.typeSketch,
  'extrude' => l.typeExtrude,
  'revolve' => l.typeRevolve,
  'fillet' => l.typeFillet3d,
  'chamfer' => l.typeChamfer,
  'shell' => l.typeShell,
  'combine' => l.typeCombine,
  _ => type,
};

/// The steps that made a body, each after the sketch it uses, in the order they are built.
List<int> stepsOf(AiocadDocument doc, int body) {
  final all = doc.steps;
  final on = {
    for (final id in all)
      if (doc.entityType(id) != 'sketch' && doc.getRef(id, 'body').id == body) ...[
        id,
        if (const ['extrude', 'revolve'].contains(doc.entityType(id))) doc.getRef(id, 'sketch').id,
      ],
  };
  return [
    for (final id in all)
      if (on.contains(id)) id,
  ];
}

class StepFields extends StatelessWidget {
  const StepFields({super.key, required this.session, required this.step, this.state, this.editable = true, this.onEdit});

  final DocumentSession session;
  final int step;

  /// Offer to draw on a sketch.
  final bool editable;

  /// Changes the feature in the view.
  final VoidCallback? onEdit;

  /// How its last build went, if it was built.
  final PartStep? state;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final doc = session.document;
    final type = doc.entityType(step);
    NumberPropField num(int id, String prop, String label, [ExprExpect e = ExprExpect.length]) =>
        NumberPropField(session: session, id: id, prop: prop, label: label, expect: e);
    Widget toggle(String prop, String label) => SwitchListTile(
      key: Key('prop-$prop-$step'),
      contentPadding: EdgeInsets.zero,
      title: Text(label),
      value: doc.getBool(step, prop),
      onChanged: (v) {
        try {
          session.edit(l.opChange(label), () => doc.setBool(step, prop, v));
        } on Object catch (e) {
          showError(context, e);
        }
      },
    );
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Padding(
          padding: const EdgeInsets.only(top: 12, bottom: 8),
          child: Text(session.nameOf(step), style: theme.textTheme.titleSmall),
        ),
        // A sketch can be built although an edge it follows is gone, say.
        if (state?.message case final message? when message.isNotEmpty)
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Text(
              message,
              key: Key('step-error-$step'),
              style: theme.textTheme.bodySmall?.copyWith(color: theme.colorScheme.error),
            ),
          ),
        if (type != 'sketch' && onEdit != null)
          Padding(
            padding: const EdgeInsets.only(bottom: 12),
            child: OutlinedButton.icon(
              key: Key('editFeature-$step'),
              icon: const Icon(Icons.edit_outlined),
              label: Text(l.editFeature),
              onPressed: onEdit,
            ),
          ),
        ...switch (type) {
          'sketch' => [
            if (editable && session.sketch != step)
              Padding(
                padding: const EdgeInsets.only(bottom: 12),
                child: OutlinedButton.icon(
                  key: Key('editSketch-$step'),
                  icon: const Icon(Icons.edit_outlined),
                  label: Text(l.editSketch),
                  onPressed: () => session.sketch = step,
                ),
              ),
            for (final (id, label, expect) in _dimensions(l, doc))
              num(id, expect == ExprExpect.angle ? 'angle' : 'length', label, expect),
            num(step, 'offset', l.propPlaneOffset),
            num(step, 'x', l.propOriginX),
            num(step, 'y', l.propOriginY),
          ],
          'extrude' => [
            if (const ['length', 'symmetric'].contains(doc.getString(step, 'extent')))
              num(step, 'length', l.propExtrudeLength),
            toggle('reverse', l.propReverse),
          ],
          'revolve' => [num(step, 'angle', l.propAngle, ExprExpect.angle), toggle('reverse', l.propReverse)],
          'fillet' => [num(step, 'radius', l.propRadius)],
          'chamfer' => [num(step, 'distance', l.propDistance)],
          'shell' => [num(step, 'thickness', l.propThickness)],
          _ => const <Widget>[],
        },
      ],
    );
  }

  /// A sketch's driving dimensions.
  List<(int, String, ExprExpect)> _dimensions(AppLocalizations l, AiocadDocument doc) => [
    for (final id in doc.listIn('dimension', step))
      if (doc.getBool(id, 'driving'))
        switch (doc.getString(id, 'kind')) {
          'angular' => (id, l.propAngle, ExprExpect.angle),
          'radius' => (id, l.propRadius, ExprExpect.length),
          'diameter' => (id, l.propDiameter, ExprExpect.length),
          'linear' => (
            id,
            switch (doc.getNumber(id, 'rotation').abs() % 180) {
              0.0 => l.propHorizontal,
              90.0 => l.propVertical,
              _ => l.propLength,
            },
            ExprExpect.length,
          ),
          _ => (id, l.propLength, ExprExpect.length),
        },
  ];
}
