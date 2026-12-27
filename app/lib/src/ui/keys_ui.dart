// SPDX-License-Identifier: GPL-3.0-or-later
// "Keys and gestures" (M8): what works where, and the short names of the tools for the command line.
import 'package:flutter/foundation.dart' show defaultTargetPlatform;
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../draft/draft_controller.dart' show toolAliases;
import '../draft/draft_view.dart';
import '../draft/tools.dart';

bool get appleKeys => defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.iOS;

/// "Ctrl+S", or "⌘S" on a Mac or iPad.
String withCtrl(AppLocalizations l, String key) => appleKeys ? '⌘$key' : l.keyCtrl(key);
String withCtrlShift(AppLocalizations l, String key) => appleKeys ? '⇧⌘$key' : l.keyCtrlShift(key);

class KeysScreen extends StatelessWidget {
  const KeysScreen({super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final short = <DraftToolKind, List<String>>{};
    for (final MapEntry(key: name, value: kind) in toolAliases.entries) {
      (short[kind] ??= []).add(name.toUpperCase());
    }
    final seen = <DraftToolKind>{};
    final sections = <(String, List<(String, String)>)>[
      (
        l.keysEverywhere,
        [
          (withCtrl(l, 'N'), l.newDocument),
          (withCtrl(l, 'O'), l.openDocument),
          (withCtrl(l, 'S'), l.save),
          (withCtrlShift(l, 'S'), l.saveAs),
          (withCtrl(l, 'E'), l.exportMenu),
          (withCtrl(l, 'P'), l.keysPrint),
          (withCtrl(l, 'W'), l.closeDocument),
          (withCtrl(l, 'Z'), l.undo),
          (withCtrlShift(l, 'Z'), l.redo),
          (withCtrl(l, '1 / 2 / 3'), l.keysModes),
          (withCtrl(l, '0'), l.fitView),
          (l.keyDelete, l.keysDelete),
          (l.keyEsc, l.keysEsc),
          ('F1', l.keysTitle),
        ],
      ),
      (
        l.keysDrawing,
        [
          (withCtrl(l, 'A'), l.selectAll),
          (withCtrl(l, 'C'), l.clipCopy),
          (withCtrl(l, 'X'), l.clipCut),
          (withCtrl(l, 'V'), l.toolPaste),
          (withCtrl(l, 'G'), l.opGroup),
          (withCtrlShift(l, 'G'), l.opUngroup),
          (l.keyEnter, l.keysEnter),
          ('F3', l.keysSnap),
          ('F8', l.keysOrtho),
          ('F9', l.keysGrid),
          ('F10', l.keysPolar),
          (l.keyShift, l.keysShift),
        ],
      ),
      (
        l.keysTyping,
        [('3000,2000', l.keysAbsolute), ('@500,0', l.keysRelative), ('@4000<30', l.keysAngle), ('2500', l.keysDistance)],
      ),
      (
        l.keysGestures,
        [
          (l.gestureOne, l.gestureOneDoes),
          (l.gestureTwo, l.gestureTwoDoes),
          (l.gestureThree, l.gestureThreeDoes),
          (l.gestureLong, l.gestureLongDoes),
          (l.gesturePen, l.gesturePenDoes),
          (l.gestureWheel, l.gestureWheelDoes),
          (l.gestureMiddle, l.gestureMiddleDoes),
          (l.gestureRight, l.gestureRightDoes),
        ],
      ),
      (l.keysWalk, [('W A S D', l.keysWalkMove), ('Q E', l.keysWalkTurn)]),
      for (final (name, tools) in [...toolGroups(l), ...planToolGroups(l), ...sheetToolGroups(l)])
        (
          l.keysTools(name),
          [
            for (final t in tools)
              if (short[t.kind] case final names? when seen.add(t.kind)) (names.join(', '), t.label),
          ],
        ),
    ];
    return Scaffold(
      appBar: AppBar(title: Text(l.keysTitle)),
      body: ListView(
        key: const Key('keysList'),
        padding: const EdgeInsets.fromLTRB(16, 0, 16, 24),
        children: [
          for (final (title, rows) in sections)
            if (rows.isNotEmpty) ...[
              Padding(
                padding: const EdgeInsets.only(top: 24, bottom: 8),
                child: Semantics(header: true, child: Text(title, style: theme.textTheme.titleMedium)),
              ),
              for (final (keys, what) in rows)
                MergeSemantics(
                  child: Padding(
                    padding: const EdgeInsets.symmetric(vertical: 4),
                    child: Row(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Expanded(
                          flex: 2,
                          child: Text(keys, style: const TextStyle(fontWeight: FontWeight.w600)),
                        ),
                        const SizedBox(width: 12),
                        Expanded(flex: 3, child: Text(what)),
                      ],
                    ),
                  ),
                ),
            ],
        ],
      ),
    );
  }
}
