// SPDX-License-Identifier: GPL-3.0-or-later
// "Clear out unused items": layers, blocks, dimension styles and fonts that nothing uses. One undo step.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import 'dialogs.dart';

Future<void> purgeDialog(BuildContext context, DocumentSession s) async {
  final l = AppLocalizations.of(context);
  final messages = ScaffoldMessenger.of(context);
  final unused = s.document.unused;
  if (unused.isEmpty) {
    messages.showSnackBar(SnackBar(content: Text(l.purgeNothing)));
    return;
  }
  final chosen = await showDialog<Set<int>>(context: context, builder: (_) => _PurgeDialog(session: s, unused: unused));
  if (chosen == null || chosen.isEmpty || !context.mounted) return;
  try {
    final gone = s.edit(l.opPurge, () => s.document.purge(chosen.toList()));
    messages.showSnackBar(
      SnackBar(content: Text(gone < chosen.length ? l.purgedSome(gone, chosen.length - gone) : l.purged(gone))),
    );
  } on AiocadCoreException catch (e) {
    showError(context, e);
  }
}

class _PurgeDialog extends StatefulWidget {
  const _PurgeDialog({required this.session, required this.unused});

  final DocumentSession session;
  final List<int> unused;

  @override
  State<_PurgeDialog> createState() => _PurgeDialogState();
}

class _PurgeDialogState extends State<_PurgeDialog> {
  late final _chosen = widget.unused.toSet();

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = widget.session;
    final kinds = {'layer': l.purgeLayers, 'block': l.purgeBlocks, 'dim_style': l.purgeDimStyles, 'font': l.purgeFonts};
    return AlertDialog(
      title: Text(l.purgeTitle),
      content: SizedBox(
        width: 420,
        child: ListView(
          shrinkWrap: true,
          children: [
            Text(l.purgeExplanation),
            for (final MapEntry(key: type, value: title) in kinds.entries)
              if (widget.unused.where((id) => s.document.entityType(id) == type).toList() case final ids when ids.isNotEmpty) ...[
                Padding(
                  padding: const EdgeInsets.only(top: 12),
                  child: Text(title, style: Theme.of(context).textTheme.titleSmall),
                ),
                for (final id in ids)
                  CheckboxListTile(
                    key: Key('purge-$id'),
                    dense: true,
                    contentPadding: EdgeInsets.zero,
                    title: Text(s.nameOf(id)),
                    value: _chosen.contains(id),
                    onChanged: (on) => setState(() => on! ? _chosen.add(id) : _chosen.remove(id)),
                  ),
              ],
          ],
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('purge-remove'),
          onPressed: _chosen.isEmpty ? null : () => Navigator.of(context).pop(_chosen),
          child: Text(l.purgeRemove(_chosen.length)),
        ),
      ],
    );
  }
}
