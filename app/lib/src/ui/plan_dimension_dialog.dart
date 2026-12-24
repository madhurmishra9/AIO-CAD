// SPDX-License-Identifier: GPL-3.0-or-later
// Typing a length into one of the plan's automatic dimensions.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';

/// Asks for the length of [d] and applies it as one undo step.
Future<void> showPlanDimensionDialog(BuildContext context, DocumentSession s, PlanDimension d) => showDialog<void>(
  context: context,
  builder: (_) => _PlanDimensionDialog(session: s, dimension: d),
);

class _PlanDimensionDialog extends StatefulWidget {
  const _PlanDimensionDialog({required this.session, required this.dimension});

  final DocumentSession session;
  final PlanDimension dimension;

  @override
  State<_PlanDimensionDialog> createState() => _PlanDimensionDialogState();
}

class _PlanDimensionDialogState extends State<_PlanDimensionDialog> {
  late final TextEditingController _text;
  late bool _from; // the left or lower end moves
  String? _error;

  PlanDimension get d => widget.dimension;

  @override
  void initState() {
    super.initState();
    final text = formatLength(d.value, widget.session.units);
    _text = TextEditingController.fromValue(
      TextEditingValue(
        text: text,
        selection: TextSelection(baseOffset: 0, extentOffset: text.length),
      ),
    );
    _from = d.to == PlanDimensionEdit.none;
  }

  @override
  void dispose() {
    _text.dispose();
    super.dispose();
  }

  void _done() {
    final s = widget.session;
    final l = AppLocalizations.of(context);
    try {
      final v = AiocadCore.instance!.evaluate(_text.text, document: s.document, expect: ExprExpect.length).value;
      s.edit(l.opPlanDimension, () => s.document.setPlanDimension(d, v, moveFrom: _from, floor: s.floor));
      Navigator.of(context).pop();
    } on ExpressionError catch (e) {
      setState(() => _error = e.message);
    } on AiocadCoreException catch (e) {
      setState(() => _error = e.message);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final edit = _from ? d.from : d.to;
    // Walls and openings can move at either end; a width or a thickness is the same both ways.
    final sides =
        d.from != PlanDimensionEdit.none &&
        d.to != PlanDimensionEdit.none &&
        (edit == PlanDimensionEdit.wall || edit == PlanDimensionEdit.width);
    final upright = d.rotation.abs() > 45;
    return AlertDialog(
      title: Text(switch (edit) {
        PlanDimensionEdit.width => l.planDimWidth,
        PlanDimensionEdit.thickness => l.planDimThickness,
        _ => l.planDimLength,
      }),
      content: SizedBox(
        width: 360,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            TextField(
              key: const Key('planDimension'),
              controller: _text,
              autofocus: true,
              decoration: InputDecoration(
                labelText: l.propLength,
                suffixText: unitSuffix(widget.session.units),
                errorText: _error,
                errorMaxLines: 4,
              ),
              onSubmitted: (_) => _done(),
            ),
            if (sides) ...[
              const SizedBox(height: 16),
              Text(l.planDimMoves, style: Theme.of(context).textTheme.labelLarge),
              const SizedBox(height: 8),
              SegmentedButton<bool>(
                key: const Key('planDimensionSide'),
                segments: [
                  ButtonSegment(value: true, label: Text(upright ? l.planDimBottom : l.planDimLeft)),
                  ButtonSegment(value: false, label: Text(upright ? l.planDimTop : l.planDimRight)),
                ],
                selected: {_from},
                onSelectionChanged: (v) => setState(() {
                  _from = v.single;
                  _error = null;
                }),
              ),
            ],
            const SizedBox(height: 12),
            Text(switch (edit) {
              PlanDimensionEdit.wall => l.planDimWallHint,
              PlanDimensionEdit.opening => l.planDimOpeningHint,
              PlanDimensionEdit.width => l.planDimWidthHint,
              PlanDimensionEdit.thickness => l.planDimThicknessHint,
              PlanDimensionEdit.none => '',
            }, style: Theme.of(context).textTheme.bodySmall),
          ],
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(key: const Key('planDimensionOk'), onPressed: _done, child: Text(l.ok)),
      ],
    );
  }
}
