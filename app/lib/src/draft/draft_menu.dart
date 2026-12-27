// SPDX-License-Identifier: GPL-3.0-or-later
// The menu of the drawing (M8): a right click, or a long press without moving. While a tool runs it has
// what the tool offers; else what can be done with the selection, and with the drawing.
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../ui/gestures.dart';
import '../ui/keys_ui.dart' show withCtrl;
import 'draft_controller.dart';
import 'draft_view.dart';
import 'tools.dart';

const _withSelection = {
  DraftToolKind.move,
  DraftToolKind.copy,
  DraftToolKind.rotate,
  DraftToolKind.scale,
  DraftToolKind.mirror,
  DraftToolKind.offset,
  DraftToolKind.array,
  DraftToolKind.join,
  DraftToolKind.explode,
  DraftToolKind.matchProperties,
};

Future<void> showDraftMenu(
  BuildContext context,
  DraftController draft,
  Offset at,
  Offset global, {
  required void Function(DraftToolKind kind) onTool,
  required VoidCallback onDelete,
  required VoidCallback onCopy,
  required VoidCallback onCut,

  /// Null: nothing was copied yet.
  VoidCallback? onPaste,

  /// The properties, where they aren't beside the drawing.
  VoidCallback? onProperties,
}) {
  final l = AppLocalizations.of(context);
  final s = draft.host.session, doc = s.document;
  final tool = draft.tool;
  if (tool != null) {
    return showMenuAt(context, global, [
      [(key: 'finish', icon: Icons.check, text: l.finishTool, keys: l.keyEnter, run: draft.enter)],
      [
        for (final o in tool.options)
          (key: 'option-${o.keyword}', icon: null, text: o.label, keys: null, run: () => draft.submit(o.keyword)),
      ],
      [(key: 'cancel', icon: Icons.close, text: l.cancelTool, keys: l.keyEsc, run: draft.escape)],
    ]);
  }
  draft.selectForMenu(at);
  final sel = s.selection;
  final tools = [for (final (_, tools) in s.plans ? planToolGroups(l) : toolGroups(l)) ...tools];
  final last = tools.where((t) => t.kind == draft.last && worksOn(t.kind, s.drawnOn)).firstOrNull;
  final rule = draft.selectedRule != null;
  final paste = (
    key: 'paste',
    icon: Icons.content_paste,
    text: l.toolPaste,
    keys: withCtrl(l, 'V'),
    run: onPaste,
  );
  return showMenuAt(context, global, [
    if (sel.isEmpty)
      [
        if (last != null)
          (key: 'repeat', icon: Icons.replay, text: l.repeatTool(last.label), keys: null, run: () => onTool(last.kind)),
        (key: 'all', icon: Icons.select_all, text: l.selectAll, keys: withCtrl(l, 'A'), run: draft.selectAll),
        paste,
      ]
    else ...[
      if (!rule)
        [
          for (final t in tools)
            if (_withSelection.contains(t.kind) && worksOn(t.kind, s.drawnOn))
              (key: t.kind.name, icon: t.icon, text: t.label, keys: null, run: () => onTool(t.kind)),
        ],
      [
        if (!rule) ...[
          (key: 'cut', icon: Icons.content_cut, text: l.clipCut, keys: withCtrl(l, 'X'), run: onCut),
          (key: 'clip', icon: Icons.content_copy, text: l.clipCopy, keys: withCtrl(l, 'C'), run: onCopy),
        ],
        paste,
      ],
      [
        if (s.canGroup) (key: 'group', icon: Icons.link, text: l.opGroup, keys: withCtrl(l, 'G'), run: () => s.group(l.opGroup)),
        if (s.groupsOf(sel).isNotEmpty)
          (key: 'ungroup', icon: Icons.link_off, text: l.opUngroup, keys: null, run: () => s.ungroup(l.opUngroup)),
        if (onProperties != null) (key: 'properties', icon: Icons.tune, text: l.properties, keys: null, run: onProperties),
        (key: 'delete', icon: Icons.delete_outline, text: l.delete, keys: l.keyDelete, run: onDelete),
      ],
    ],
    [
      (
        key: 'undo',
        icon: Icons.undo,
        text: doc.canUndo ? l.undoWhat(doc.undoLabel) : l.undo,
        keys: withCtrl(l, 'Z'),
        run: doc.canUndo ? s.undo : null,
      ),
      if (doc.canRedo) (key: 'redo', icon: Icons.redo, text: l.redoWhat(doc.redoLabel), keys: null, run: s.redo),
      (key: 'fit', icon: Icons.fit_screen, text: l.fitView, keys: withCtrl(l, '0'), run: draft.viewport.fitAll),
    ],
  ]);
}
