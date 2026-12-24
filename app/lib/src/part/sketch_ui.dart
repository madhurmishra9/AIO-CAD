// SPDX-License-Identifier: GPL-3.0-or-later
// Starting a sketch, and the bar over the drawing while one is drawn on.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../ui/dialogs.dart';
import 'part_controller.dart';

/// Starts a sketch: on the selected face if one flat face is selected, else on the plane the user
/// picks.
Future<void> startSketch(BuildContext context, DocumentSession session, PartController part) async {
  final l = AppLocalizations.of(context);
  if (part.shapes case [final ShapeRef face] when face.kind == 'face' && !face.isCut) {
    try {
      if (session.document.describeShape(face).type == 'plane') {
        session.addSketch(l.opAddSketch, face: face);
        return;
      }
    } on AiocadCoreException {
      // Gone since it was selected: choose a plane.
    } on Object catch (e) {
      showError(context, e);
      return;
    }
  }
  await showDialog<void>(
    context: context,
    builder: (_) => _PlaneDialog(session: session),
  );
}

class _PlaneDialog extends StatefulWidget {
  const _PlaneDialog({required this.session});

  final DocumentSession session;

  @override
  State<_PlaneDialog> createState() => _PlaneDialogState();
}

class _PlaneDialogState extends State<_PlaneDialog> {
  final _offset = TextEditingController();
  String _plane = 'xy';
  String? _error;

  @override
  void dispose() {
    _offset.dispose();
    super.dispose();
  }

  void _start() {
    try {
      widget.session.addSketch(
        AppLocalizations.of(context).opAddSketch,
        plane: _plane,
        offset: _offset.text.trim(),
      );
      Navigator.of(context).pop();
    } on AiocadCoreException catch (e) {
      setState(() => _error = e.message);
    } on FormatException catch (e) {
      setState(() => _error = e.message);
    } on ExpressionError catch (e) {
      setState(() => _error = e.message);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return AlertDialog(
      title: Text(l.sketchTitle),
      scrollable: true,
      content: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          RadioGroup<String>(
            groupValue: _plane,
            onChanged: (v) => setState(() => _plane = v ?? _plane),
            child: Column(
              children: [
                for (final (plane, label) in [
                  ('xy', l.planeTop),
                  ('xz', l.planeFront),
                  ('yz', l.planeRight),
                ])
                  RadioListTile<String>(
                    key: Key('plane-$plane'),
                    contentPadding: EdgeInsets.zero,
                    value: plane,
                    title: Text(label),
                  ),
              ],
            ),
          ),
          const SizedBox(height: 8),
          TextField(
            key: const Key('sketchOffset'),
            controller: _offset,
            onSubmitted: (_) => _start(),
            decoration: InputDecoration(
              labelText: l.propPlaneOffset,
              hintText: '0',
              suffixText: unitSuffix(widget.session.units),
              errorText: _error,
              errorMaxLines: 3,
            ),
          ),
          const SizedBox(height: 16),
          Text(l.sketchOnFaceHint, style: Theme.of(context).textTheme.bodySmall),
        ],
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(key: const Key('sketchStart'), onPressed: _start, child: Text(l.sketchStart)),
      ],
    );
  }
}

/// Which sketch is drawn on, what is wrong with it, and the way back to the part.
class SketchBar extends StatelessWidget {
  const SketchBar({super.key, required this.session, required this.part});

  final DocumentSession session;
  final PartController part;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    return ListenableBuilder(
      listenable: Listenable.merge([session, part]),
      builder: (context, _) {
        final id = session.sketch;
        if (id == 0) return const SizedBox();
        final message = part.state.step(id)?.message ?? '';
        return Material(
          color: theme.colorScheme.secondaryContainer,
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 4),
            child: Row(
              children: [
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(session.nameOf(id), overflow: TextOverflow.ellipsis, style: theme.textTheme.titleSmall),
                      if (message.isNotEmpty)
                        Text(
                          message,
                          key: const Key('sketchMessage'),
                          style: theme.textTheme.bodySmall?.copyWith(color: theme.colorScheme.error),
                        ),
                    ],
                  ),
                ),
                const SizedBox(width: 8),
                FilledButton.icon(
                  key: const Key('finishSketch'),
                  icon: const Icon(Icons.check),
                  label: Text(l.finishSketch),
                  onPressed: session.finishSketch,
                ),
              ],
            ),
          ),
        );
      },
    );
  }
}
