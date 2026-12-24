// SPDX-License-Identifier: GPL-3.0-or-later
// The floors of a building (ADR-023): which one is drawn on, and adding, copying, ordering and
// deleting them.
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../ui/dialogs.dart';
import '../ui/draft_panels.dart' show NumberPropField;
import '../ui/panels.dart' show ValueField;

/// The name a floor right above or below is offered: "Floor 2", "Basement 1", counted from the ground
/// floor, or with the first number not taken.
String nextFloorName(AppLocalizations l, List<FloorInfo> floors, FloorInfo beside, {required bool above}) {
  final used = {for (final f in floors) f.name};
  final order = beside.order + (above ? 1 : -1);
  for (var n = order == 0 ? 1 : order.abs(); ; n++) {
    final name = order < 0 ? l.floorBasement(n) : l.floorNumber(n);
    if (!used.contains(name)) return name;
  }
}

/// Which floor shows, with a step up and down. The name opens [FloorsPanel].
class FloorSwitcher extends StatelessWidget {
  const FloorSwitcher({super.key, required this.session, required this.phone});

  final DocumentSession session;
  final bool phone;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final floors = s.document.floors;
    final at = floors.indexWhere((f) => f.id == s.floor);
    Widget step(String key, IconData icon, String tip, int to) => IconButton(
      key: Key(key),
      visualDensity: VisualDensity.compact,
      iconSize: 18,
      tooltip: tip,
      icon: Icon(icon),
      onPressed: to < 0 || to >= floors.length ? null : () => s.floor = floors[to].id,
    );
    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        if (floors.length > 1) step('floorDown', Icons.arrow_downward, l.floorDown, at - 1),
        TextButton.icon(
          key: const Key('floorSwitcher'),
          icon: const Icon(Icons.layers_outlined, size: 18),
          label: ConstrainedBox(
            constraints: BoxConstraints(maxWidth: phone ? 120 : 200),
            child: Text(floors[at < 0 ? 0 : at].name, overflow: TextOverflow.ellipsis),
          ),
          onPressed: () => unawaited(showFloors(context, s, phone: phone)),
        ),
        if (floors.length > 1) step('floorUp', Icons.arrow_upward, l.floorUp, at + 1),
      ],
    );
  }
}

/// The floors in a sheet from below (phones) or a dialog.
Future<void> showFloors(BuildContext context, DocumentSession s, {required bool phone}) {
  if (phone) {
    return showModalBottomSheet<void>(
      context: context,
      isScrollControlled: true,
      builder: (context) => SafeArea(
        child: Padding(
          padding: EdgeInsets.only(bottom: MediaQuery.viewInsetsOf(context).bottom),
          child: ConstrainedBox(
            constraints: BoxConstraints(maxHeight: MediaQuery.sizeOf(context).height * 0.8),
            child: FloorsPanel(session: s),
          ),
        ),
      ),
    );
  }
  final l = AppLocalizations.of(context);
  return showDialog<void>(
    context: context,
    builder: (context) => AlertDialog(
      title: Text(l.floors),
      contentPadding: const EdgeInsets.fromLTRB(8, 16, 8, 0),
      content: SizedBox(width: 420, child: FloorsPanel(session: s)),
      actions: [
        TextButton(key: const Key('floorsClose'), onPressed: () => Navigator.of(context).pop(), child: Text(l.close)),
      ],
    ),
  );
}

/// The floors, the highest on top. Tapping one shows it; below them are its name and heights.
class FloorsPanel extends StatelessWidget {
  const FloorsPanel({super.key, required this.session});

  final DocumentSession session;

  void _try(BuildContext context, void Function() f) {
    try {
      f();
    } on Object catch (e) {
      showError(context, e);
    }
  }

  Future<void> _add(BuildContext context, List<FloorInfo> floors, FloorInfo beside, {required bool above}) async {
    final l = AppLocalizations.of(context);
    final name = await askText(
      context,
      title: above ? l.floorAddAbove : l.floorAddBelow,
      initial: nextFloorName(l, floors, beside, above: above),
      action: l.floorAdd,
    );
    if (name == null || !context.mounted) return;
    _try(context, () {
      session.floor = session.edit(l.opFloorAdd, () => session.document.addFloor(name, beside: beside.id, above: above));
    });
  }

  Future<void> _copy(BuildContext context, List<FloorInfo> floors, FloorInfo from) async {
    final l = AppLocalizations.of(context);
    final what = await showDialog<_Copy>(
      context: context,
      builder: (_) => _CopyFloorDialog(
        name: nextFloorName(l, floors, from, above: true),
        from: from.name,
        hasRoof: session.document.listIn('roof', from.id).isNotEmpty,
      ),
    );
    if (what == null || !context.mounted) return;
    _try(context, () {
      session.floor = session.edit(
        l.opFloorCopy,
        () => session.document.copyFloor(
          from.id,
          what.name,
          rooms: what.rooms,
          stairs: what.stairs,
          drawing: what.drawing,
          roofsUp: what.roofsUp,
        ),
      );
    });
  }

  Future<void> _delete(BuildContext context, FloorInfo f) async {
    final l = AppLocalizations.of(context);
    final things = [...draftTypes, ...planTypes].fold(0, (n, t) => n + session.document.listIn(t, f.id).length);
    if (things > 0) {
      final go = await confirm(
        context,
        title: l.floorDeleteTitle(f.name),
        message: l.floorDeleteMessage(things),
        action: l.delete,
      );
      if (!go || !context.mounted) return;
    }
    _try(context, () => session.edit(l.opFloorDelete, () => session.document.removeEntity(f.id)));
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: session,
    builder: (context, _) {
      final l = AppLocalizations.of(context);
      final s = session, doc = s.document;
      final floors = doc.floors;
      final at = floors.indexWhere((f) => f.id == s.floor);
      final now = floors[at < 0 ? 0 : at];
      final units = s.units;
      String length(double mm) => '${formatLength(mm, units)} ${unitSuffix(units)}'.trim();
      final settings = now.id == 0 ? AC_ENTITY_DOCUMENT : now.id;
      return ListView(
        key: const Key('floorsPanel'),
        shrinkWrap: true,
        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 8),
        children: [
          for (final f in floors.reversed)
            ListTile(
              key: Key('floor-${f.id}'),
              dense: true,
              selected: f.id == now.id,
              leading: Icon(f.id == now.id ? Icons.radio_button_checked : Icons.radio_button_off, size: 20),
              title: Text(f.name),
              subtitle: Text(l.floorHeights('${f.floor > 0 ? '+' : ''}${length(f.floor)}', length(f.height))),
              onTap: () => s.floor = f.id,
            ),
          const Divider(),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 8),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                ValueField(
                  key: Key('floor-name-${now.id}'),
                  label: l.propName,
                  value: now.name,
                  onCommit: (t) {
                    if (t.trim().isEmpty) return;
                    now.id == 0
                        ? s.edit(l.opFloorRename, () => doc.setString(AC_ENTITY_DOCUMENT, 'ground_name', t.trim()))
                        : s.rename(l.opFloorRename, now.id, t.trim());
                  },
                ),
                Row(
                  children: [
                    Expanded(
                      child: NumberPropField(
                        session: s,
                        id: settings,
                        prop: now.id == 0 ? 'storey_height' : 'height',
                        label: l.floorHeight,
                      ),
                    ),
                    const SizedBox(width: 12),
                    Expanded(
                      child: NumberPropField(session: s, id: settings, prop: 'slab_thickness', label: l.floorSlab),
                    ),
                  ],
                ),
                if (now.id != 0)
                  SwitchListTile(
                    key: const Key('floorBelow'),
                    contentPadding: EdgeInsets.zero,
                    title: Text(l.floorShowBelow),
                    value: now.below,
                    onChanged: (v) => _try(
                      context,
                      () => s.edit(l.opChange(l.floorShowBelow), () => doc.setBool(now.id, 'below', v)),
                    ),
                  ),
                if (floors.length > 1)
                  SwitchListTile(
                    key: const Key('floorUpTo'),
                    contentPadding: EdgeInsets.zero,
                    title: Text(l.floorUpTo),
                    value: s.upToFloor,
                    onChanged: (v) => s.upToFloor = v,
                  ),
                Wrap(
                  spacing: 4,
                  runSpacing: 4,
                  children: [
                    FilledButton.tonal(
                      key: const Key('floorAddAbove'),
                      onPressed: () => unawaited(_add(context, floors, now, above: true)),
                      child: Text(l.floorAddAbove),
                    ),
                    FilledButton.tonal(
                      key: const Key('floorAddBelow'),
                      onPressed: () => unawaited(_add(context, floors, now, above: false)),
                      child: Text(l.floorAddBelow),
                    ),
                    FilledButton.tonal(
                      key: const Key('floorCopy'),
                      onPressed: () => unawaited(_copy(context, floors, now)),
                      child: Text(l.floorCopy),
                    ),
                    if (now.id != 0) ...[
                      IconButton(
                        key: const Key('floorMoveUp'),
                        tooltip: l.floorMoveUp,
                        icon: const Icon(Icons.arrow_upward),
                        onPressed: at + 1 < floors.length
                            ? () => _try(context, () => s.edit(l.opFloorMove, () => doc.moveFloor(now.id, 1)))
                            : null,
                      ),
                      IconButton(
                        key: const Key('floorMoveDown'),
                        tooltip: l.floorMoveDown,
                        icon: const Icon(Icons.arrow_downward),
                        onPressed: at > 0
                            ? () => _try(context, () => s.edit(l.opFloorMove, () => doc.moveFloor(now.id, -1)))
                            : null,
                      ),
                      IconButton(
                        key: const Key('floorDelete'),
                        tooltip: l.floorDelete,
                        icon: const Icon(Icons.delete_outline),
                        onPressed: () => unawaited(_delete(context, now)),
                      ),
                    ],
                  ],
                ),
              ],
            ),
          ),
        ],
      );
    },
  );
}

typedef _Copy = ({String name, bool rooms, bool stairs, bool drawing, bool roofsUp});

class _CopyFloorDialog extends StatefulWidget {
  const _CopyFloorDialog({required this.name, required this.from, required this.hasRoof});

  final String name, from;
  final bool hasRoof;

  @override
  State<_CopyFloorDialog> createState() => _CopyFloorDialogState();
}

class _CopyFloorDialogState extends State<_CopyFloorDialog> {
  late final _name = TextEditingController(text: widget.name);
  bool _rooms = false, _stairs = false, _drawing = false;
  late bool _roofsUp = widget.hasRoof;

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    Widget check(String key, String label, bool value, ValueChanged<bool> set) => CheckboxListTile(
      key: Key(key),
      contentPadding: EdgeInsets.zero,
      controlAffinity: ListTileControlAffinity.leading,
      dense: true,
      title: Text(label),
      value: value,
      onChanged: (v) => setState(() => set(v ?? false)),
    );
    return AlertDialog(
      title: Text(l.floorCopyTitle(widget.from)),
      scrollable: true,
      content: SizedBox(
        width: 360,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            TextField(
              key: const Key('floorCopyName'),
              controller: _name,
              decoration: InputDecoration(labelText: l.propName, isDense: true),
            ),
            const SizedBox(height: 12),
            Text(l.floorCopyAlways, style: Theme.of(context).textTheme.bodySmall),
            check('floorCopyRooms', l.floorCopyRooms, _rooms, (v) => _rooms = v),
            check('floorCopyStairs', l.floorCopyStairs, _stairs, (v) => _stairs = v),
            check('floorCopyDrawing', l.floorCopyDrawing, _drawing, (v) => _drawing = v),
            if (widget.hasRoof) check('floorCopyRoofs', l.floorCopyRoofs, _roofsUp, (v) => _roofsUp = v),
          ],
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('floorCopyOk'),
          onPressed: () => Navigator.of(context).pop((
            name: _name.text.trim().isEmpty ? widget.name : _name.text.trim(),
            rooms: _rooms,
            stairs: _stairs,
            drawing: _drawing,
            roofsUp: _roofsUp,
          )),
          child: Text(l.floorCopyDo),
        ),
      ],
    );
  }
}
