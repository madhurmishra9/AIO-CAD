// SPDX-License-Identifier: GPL-3.0-or-later
// Export of solids: STL, STEP (M5), IGES, glTF and OBJ (M8).
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/workspace.dart';
import '../ui/dialogs.dart';

typedef _Choice = ({StlFineness fineness, bool selected});

/// The solids, or the assembly's parts, in [format]. Asks how fine it should be where that matters.
Future<void> exportSolids(BuildContext context, Workspace ws, DocumentSession s, SolidFormat format) async {
  final bodies = s.assembly != 0 ? const <int>[] : _selectedBodies(s);
  // A plan's faces are flat.
  if (!format.meshed || (s.bodies.isEmpty && s.meshes.isEmpty)) return _export(context, ws, s, format, StlFineness.normal, const []);
  final choice = await showDialog<_Choice>(
    context: context,
    builder: (context) => _MeshDialog(format: format, selection: bodies.isNotEmpty),
  );
  if (choice == null || !context.mounted) return;
  await _export(context, ws, s, format, choice.fineness, choice.selected ? bodies : const []);
}

List<int> _selectedBodies(DocumentSession s) => [
  for (final id in s.selection)
    if (s.document.exists(id) && const ['body', 'mesh'].contains(s.document.entityType(id))) id,
];

Future<void> _export(
  BuildContext context,
  Workspace ws,
  DocumentSession s,
  SolidFormat format,
  StlFineness fineness,
  List<int> bodies,
) async {
  final l = AppLocalizations.of(context);
  try {
    final r = await ws.exportPart(s, format, l.saving, fineness: fineness, bodies: bodies);
    if (r == null || !context.mounted) return;
    final done = switch (format) {
      SolidFormat.stl => l.stlExported(r.bodies, r.triangles),
      SolidFormat.step => l.stepExported(r.bodies),
      SolidFormat.iges => l.igesExported(r.bodies),
      SolidFormat.gltf => l.sceneExported('glTF', r.bodies, r.triangles),
      SolidFormat.obj => l.sceneExported('OBJ', r.bodies, r.triangles),
    };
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

class _MeshDialog extends StatefulWidget {
  const _MeshDialog({required this.format, required this.selection});
  final SolidFormat format;

  /// Bodies are selected.
  final bool selection;

  @override
  State<_MeshDialog> createState() => _MeshDialogState();
}

class _MeshDialogState extends State<_MeshDialog> {
  StlFineness _fineness = StlFineness.normal;
  late bool _selected = widget.selection;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return AlertDialog(
      title: Text(l.exportAs(switch (widget.format) { SolidFormat.gltf => 'glTF', SolidFormat.obj => 'OBJ', _ => 'STL' })),
      content: SingleChildScrollView(
        child: RadioGroup<StlFineness>(
          groupValue: _fineness,
          onChanged: (v) => setState(() => _fineness = v ?? _fineness),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(switch (widget.format) {
                SolidFormat.gltf => l.gltfNote,
                SolidFormat.obj => l.objNote,
                _ => l.stlNote,
              }),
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
          onPressed: () => Navigator.of(context).pop<_Choice>((fineness: _fineness, selected: _selected)),
          child: Text(l.export),
        ),
      ],
    );
  }
}
