// SPDX-License-Identifier: GPL-3.0-or-later
// Plan mode panels (M3): the room schedule.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../ui/dialogs.dart';
import 'plan_tools.dart' show nextRoomName;

/// The room schedule: every room and unnamed space with its carpet and built-up areas and
/// perimeter, then the totals. Tap a room to select it; name an unnamed space in place.
class RoomSchedulePanel extends StatelessWidget {
  const RoomSchedulePanel({super.key, required this.session});

  final DocumentSession session;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    return ListenableBuilder(
      listenable: session,
      builder: (context, _) {
        final doc = session.document;
        final units = session.units;
        String area(double a) => formatFloorArea(a, units);
        final info = doc.planInfo(floor: session.floor);
        if (info.rows.isEmpty && info.roomProblems.isEmpty) {
          return Padding(padding: const EdgeInsets.all(16), child: Text(l.scheduleEmpty));
        }
        final unnamed = [
          for (final s in info.spaces)
            if (s.enclosed && s.room == 0) s,
        ];
        var nextUnnamed = 0;
        final selection = session.selection;
        return ListView(
          key: const Key('roomSchedule'),
          children: [
            for (final (i, r) in info.rows.indexed)
              Builder(
                builder: (context) {
                  final space = r.room == 0 && nextUnnamed < unnamed.length ? unnamed[nextUnnamed++] : null;
                  return ListTile(
                    key: Key('schedule-row-$i'),
                    dense: true,
                    selected: r.room != 0 && selection.contains(r.room),
                    title: Text(
                      r.room == 0 ? l.unnamedSpace : r.name,
                      style: r.room == 0 ? TextStyle(color: theme.colorScheme.onSurfaceVariant) : null,
                    ),
                    subtitle: Text(
                      l.scheduleRowText(
                        area(r.carpet),
                        area(r.builtUp),
                        '${formatLength(r.perimeter, units)} ${unitSuffix(units)}'.trim(),
                      ),
                    ),
                    trailing: space == null
                        ? null
                        : IconButton(
                            key: Key('name-space-$i'),
                            tooltip: l.nameSpace,
                            icon: const Icon(Icons.edit_outlined),
                            onPressed: () async {
                              final name = await askText(
                                context,
                                title: l.roomNameTitle,
                                initial: nextRoomName(doc, l),
                                action: l.ok,
                              );
                              if (name == null) return;
                              final id = session.edit(l.toolRoom, () {
                                final id = doc.createEntity('room', name: name);
                                doc.setPoint(id, 'label', space.interiorPoint);
                                doc.setRef(id, 'owner', EntityRef(session.floor));
                                return id;
                              });
                              session.selected = id;
                            },
                          ),
                    onTap: r.room == 0 ? null : () => session.selected = r.room,
                  );
                },
              ),
            for (final MapEntry(key: id, value: problem) in info.roomProblems.entries)
              ListTile(
                key: Key('schedule-problem-$id'),
                dense: true,
                leading: Icon(Icons.warning_amber_outlined, color: theme.colorScheme.error),
                title: Text(doc.entityName(id).isEmpty ? l.typeRoom : doc.entityName(id)),
                subtitle: Text(problem),
                selected: selection.contains(id),
                onTap: () => session.selected = id,
              ),
            const Divider(),
            ListTile(
              key: const Key('scheduleTotals'),
              dense: true,
              title: Text(l.scheduleTotal),
              subtitle: Text(l.scheduleTotalText(area(info.carpet), area(info.builtUp), area(info.floorBuiltUp))),
            ),
          ],
        );
      },
    );
  }
}
