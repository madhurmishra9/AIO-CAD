// SPDX-License-Identifier: GPL-3.0-or-later
// Export as STL… and Export as STEP… (M5).
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/workspace.dart';
import '../ui/dialogs.dart';

typedef _StlChoice = ({StlFineness fineness, bool selected});

/// Asks how fine it should be, and exports.
Future<void> exportStl(BuildContext context, Workspace ws, DocumentSession s) async {
  final bodies = s.assembly != 0 ? const <int>[] : _selectedBodies(s);
  final choice = await showDialog<_StlChoice>(
    context: context,
    builder: (context) => _StlDialog(selection: bodies.isNotEmpty),
  );
  if (choice == null || !context.mounted) return;
  await _export(context, ws, s, choice.fineness, choice.selected ? bodies : const []);
}

/// STEP has nothing to choose: all bodies that show, or the assembly's parts, exactly.
Future<void> exportStep(BuildContext context, Workspace ws, DocumentSession s) => _export(context, ws, s, null, const []);

List<int> _selectedBodies(DocumentSession s) => [
  for (final id in s.selection)
    if (s.document.exists(id) && const ['body', 'mesh'].contains(s.document.entityType(id))) id,
];

Future<void> _export(
  BuildContext context,
  Workspace ws,
  DocumentSession s,
  StlFineness? fineness,
  List<int> bodies,
) async {
  final l = AppLocalizations.of(context);
  try {
    final r = await ws.exportPart(s, fineness, l.saving, bodies: bodies);
    if (r == null || !context.mounted) return;
    final done = fineness == null ? l.stepExported(r.bodies) : l.stlExported(r.bodies, r.triangles);
    final doc = s.document;
    final problems = [
      if (r.failed.isNotEmpty) l.exportFailedSteps([for (final id in r.failed) if (doc.exists(id)) s.nameOf(id)].join(', ')),
      if (doc.rollback != 0) l.exportRolledBack(s.nameOf(doc.rollback)),
      if (!r.closed) l.exportOpen,
    ];
    if (problems.isEmpty) {
      ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(done)));
      return;
    }
    await showDialog<void>(
      context: context,
      builder: (context) => AlertDialog(
        key: const Key('exportProblems'),
        title: Text(l.exportedWithProblems),
        content: SingleChildScrollView(child: Text([done, ...problems].join('\n\n'))),
        actions: [TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.ok))],
      ),
    );
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
  }
}

class _StlDialog extends StatefulWidget {
  const _StlDialog({required this.selection});

  /// Bodies are selected.
  final bool selection;

  @override
  State<_StlDialog> createState() => _StlDialogState();
}

class _StlDialogState extends State<_StlDialog> {
  StlFineness _fineness = StlFineness.normal;
  late bool _selected = widget.selection;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return AlertDialog(
      title: Text(l.stlTitle),
      content: SingleChildScrollView(
        child: RadioGroup<StlFineness>(
          groupValue: _fineness,
          onChanged: (v) => setState(() => _fineness = v ?? _fineness),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(l.stlNote),
              for (final (f, name) in [
                (StlFineness.coarse, l.stlCoarse),
                (StlFineness.normal, l.stlNormal),
                (StlFineness.fine, l.stlFine),
              ])
                RadioListTile(
                  key: Key('stl-${f.name}'),
                  contentPadding: EdgeInsets.zero,
                  value: f,
                  title: Text(name),
                ),
              if (widget.selection)
                CheckboxListTile(
                  key: const Key('stlSelected'),
                  contentPadding: EdgeInsets.zero,
                  controlAffinity: ListTileControlAffinity.leading,
                  value: _selected,
                  onChanged: (v) => setState(() => _selected = v ?? false),
                  title: Text(l.onlySelectedBodies),
                ),
            ],
          ),
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('stlExport'),
          onPressed: () => Navigator.of(context).pop<_StlChoice>((fineness: _fineness, selected: _selected)),
          child: Text(l.export),
        ),
      ],
    );
  }
}
