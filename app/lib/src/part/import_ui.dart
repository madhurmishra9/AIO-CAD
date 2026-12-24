// SPDX-License-Identifier: GPL-3.0-or-later
// Import a 3D file… (M7): which of its parts, in what unit, and where to.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../model/workspace.dart';
import '../ui/dialogs.dart';

/// Picks a file and adds its parts to the document.
Future<void> importModel(BuildContext context, Workspace ws, DocumentSession s) async {
  final l = AppLocalizations.of(context);
  try {
    final picked = await ws.services.dialogs.pickModel();
    if (picked == null) return;
    await ws.importModel(s, picked.name, l, path: picked.path, bytes: picked.path == null ? picked.bytes : null);
  } on Object catch (e) {
    if (e is AiocadCoreException && e.status == AC_ERR_CANCELLED) return;
    if (context.mounted) showError(context, e);
  }
}

/// Asks what to import, if there is something to choose or to know. Null: cancelled.
Future<ModelChoice?> chooseModel(GlobalKey<NavigatorState> navigator, ModelFile file, String name, String units) async {
  final plain = !file.isMesh && file.parts.length == 1 && !file.parts.single.damaged && file.loose == 0;
  final context = navigator.currentContext;
  if (plain || context == null || !context.mounted) return const ModelChoice();
  return showDialog<ModelChoice>(
    context: context,
    builder: (_) => _ImportDialog(file: file, name: name, units: units),
  );
}

/// The units mesh files are made in: the files don't say.
const _units = [('mm', 1.0), ('cm', 10.0), ('m', 1000.0), ('in', 25.4), ('ft', 304.8)];

class _ImportDialog extends StatefulWidget {
  const _ImportDialog({required this.file, required this.name, required this.units});

  final ModelFile file;
  final String name, units;

  @override
  State<_ImportDialog> createState() => _ImportDialogState();
}

class _ImportDialogState extends State<_ImportDialog> {
  late final _parts = widget.file.parts;
  late final _chosen = <int>{
    for (final (i, p) in _parts.indexed)
      if (!p.damaged) i,
  };
  double _scale = 1;
  bool _centre = false;

  int get _usable => _parts.where((p) => !p.damaged).length;

  String _size(ModelPart p) =>
      [for (final v in p.size) formatLength(v * _scale, widget.units)].join(' × ') +
      (widget.units == 'ft-in' ? '' : ' ${widget.units}');

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final file = widget.file;
    return AlertDialog(
      key: const Key('importDialog'),
      title: Text(l.importTitle(widget.name)),
      content: SizedBox(
        width: 420,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (file.isMesh) ..._mesh(l, theme) else ..._list(l),
              if (file.isDocument) Text(l.importDocumentNote) else CheckboxListTile(
                key: const Key('importCentre'),
                contentPadding: EdgeInsets.zero,
                controlAffinity: ListTileControlAffinity.leading,
                value: _centre,
                onChanged: (v) => setState(() => _centre = v ?? false),
                title: Text(l.importCentre),
                subtitle: Text(l.importCentreNote),
              ),
              if (file.loose > 0)
                Padding(
                  padding: const EdgeInsets.only(top: 8),
                  child: Text(l.importLoose(file.loose), key: const Key('importLoose')),
                ),
            ],
          ),
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('importGo'),
          onPressed: _chosen.isEmpty
              ? null
              : () => Navigator.of(context).pop(
                  ModelChoice(parts: [..._chosen]..sort(), scale: _scale, centre: _centre),
                ),
          child: Text(l.importAction),
        ),
      ],
    );
  }

  List<Widget> _mesh(AppLocalizations l, ThemeData theme) => [
    Text(l.importMeshNote(_parts.single.faces)),
    if (!widget.file.isClosed)
      Padding(padding: const EdgeInsets.only(top: 8), child: Text(l.importMeshOpen, key: const Key('importMeshOpen'))),
    const SizedBox(height: 12),
    DropdownButtonFormField<double>(
      key: const Key('importUnit'),
      initialValue: _scale,
      decoration: InputDecoration(labelText: l.importUnit, helperText: _size(_parts.single)),
      items: [for (final (name, mm) in _units) DropdownMenuItem(value: mm, child: Text(name))],
      onChanged: (v) => setState(() => _scale = v ?? _scale),
    ),
    const SizedBox(height: 8),
  ];

  List<Widget> _list(AppLocalizations l) {
    final all = _chosen.length == _usable;
    return [
      if (_usable > 1)
        CheckboxListTile(
          key: const Key('importAll'),
          contentPadding: EdgeInsets.zero,
          controlAffinity: ListTileControlAffinity.leading,
          tristate: true,
          value: all ? true : (_chosen.isEmpty ? false : null),
          onChanged: (_) => setState(() {
            _chosen.clear();
            if (!all) _chosen.addAll([for (final (i, p) in _parts.indexed) if (!p.damaged) i]);
          }),
          title: Text(l.importAllParts(_usable)),
        ),
      // Its own list, so that a file of thousands of parts scrolls smoothly.
      SizedBox(
        height: math.min(_parts.length * 64.0, 320),
        child: ListView.builder(
          itemCount: _parts.length,
          itemExtent: 64,
          itemBuilder: (context, i) {
            final p = _parts[i];
            return CheckboxListTile(
              key: Key('importPart-$i'),
              contentPadding: const EdgeInsets.only(left: 8),
              controlAffinity: ListTileControlAffinity.leading,
              value: _chosen.contains(i),
              onChanged: p.damaged ? null : (v) => setState(() => v! ? _chosen.add(i) : _chosen.remove(i)),
              title: Text(p.name.isEmpty ? l.importUnnamed(i + 1) : p.name, overflow: TextOverflow.ellipsis),
              subtitle: Text(p.damaged ? l.importDamaged : _size(p), overflow: TextOverflow.ellipsis),
            );
          },
        ),
      ),
    ];
  }
}
