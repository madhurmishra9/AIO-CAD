// SPDX-License-Identifier: GPL-3.0-or-later
// Assemblies in the app (ADR-024): adding parts, the list of parts and mates, their properties, and
// the bar while a mate is made or changed.
import 'dart:async';
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../model/workspace.dart';
import '../ui/gestures.dart';
import '../ui/dialogs.dart';
import '../ui/draft_panels.dart' show NumberPropField;
import '../ui/panels.dart' show ValueField;
import 'assembly_editor.dart';
import 'import_ui.dart' show importModel;
import 'part_controller.dart';

String mateLabel(AppLocalizations l, MateKind kind) => switch (kind) {
  MateKind.against => l.mateAgainst,
  MateKind.level => l.mateLevel,
  MateKind.axis => l.mateAxis,
};

IconData mateIcon(MateKind kind) => switch (kind) {
  MateKind.against => Icons.vertical_align_center,
  MateKind.level => Icons.align_vertical_bottom,
  MateKind.axis => Icons.filter_center_focus,
};

MateKind _kindOf(AiocadDocument doc, int mate) => MateKind.values.byName(doc.getString(mate, 'kind'));

/// "Box – Lid": the parts a mate holds together.
String matedParts(DocumentSession s, int mate) =>
    [for (final r in s.document.getShapes(mate, 'shapes')) s.document.exists(r.of) ? s.nameOf(r.of) : '?'].join(' – ');

/// How a part can still move, in words.
String freedomText(AppLocalizations l, DocumentSession s, PartState state, int instance) {
  if (s.document.getBool(instance, 'fixed')) return l.partFixed;
  return switch (state.assemblies[s.document.getRef(instance, 'owner').id]?.freedom[instance]) {
    null || < 0 => '',
    0 => l.partHeld,
    final n => l.partFree(n),
  };
}

/// Asks for a name, makes an assembly and shows it.
Future<void> newAssembly(BuildContext context, DocumentSession s) async {
  final l = AppLocalizations.of(context);
  final name = await askText(
    context,
    title: l.newAssembly,
    initial: l.assemblyName(s.assemblies.length + 1),
    action: l.create,
  );
  if (name == null || s.document.isDisposed) return;
  s.addAssembly(l.newAssembly, name);
}

/// Adds parts to the assembly that shows: bodies of this document, or of a file.
Future<void> addParts(BuildContext context, Workspace ws, DocumentSession s) async {
  final l = AppLocalizations.of(context);
  final assembly = s.assembly;
  final bodies = s.bodies.isEmpty
      ? const <int>[]
      : await showDialog<List<int>>(context: context, builder: (_) => _AddPartsDialog(session: s));
  if (bodies == null || !context.mounted || s.document.isDisposed || s.assembly != assembly) return;
  try {
    if (bodies.isNotEmpty) return s.addParts(l.addPart, bodies);
    await addPartsFromFile(context, ws, s);
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
  }
}

/// Copies parts of a file into the document, with their steps if it is another document, and adds one
/// of each to the assembly.
Future<void> addPartsFromFile(BuildContext context, Workspace ws, DocumentSession s) async {
  final l = AppLocalizations.of(context);
  final doc = s.document, assembly = s.assembly, before = doc.lastEdit;
  await importModel(context, ws, s);
  if (doc.isDisposed || doc.lastEdit == before) return;
  final edit = doc.lastEdit;
  final bodies = [
    for (final id in s.selection)
      if (doc.entityType(id) == 'body') id,
  ];
  // They go beside the others by their size, which is known once they are built.
  while (doc.partBusy) {
    await Future<void>.delayed(const Duration(milliseconds: 50));
    if (doc.isDisposed) return;
  }
  if (!context.mounted || s.assembly != assembly || !bodies.every(doc.exists)) return;
  if (bodies.isEmpty) throw StateError(l.meshNoPart);
  s.addParts(l.addPart, bodies, continues: doc.lastEdit == edit ? edit : 0);
}

class _AddPartsDialog extends StatefulWidget {
  const _AddPartsDialog({required this.session});

  final DocumentSession session;

  @override
  State<_AddPartsDialog> createState() => _AddPartsDialogState();
}

class _AddPartsDialogState extends State<_AddPartsDialog> {
  late final _bodies = widget.session.bodies;
  late final Map<int, int> _count = {for (final b in _bodies) b: 0};

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = widget.session;
    final n = _count.values.fold(0, (a, b) => a + b);
    return AlertDialog(
      key: const Key('addPartsDialog'),
      title: Text(l.addPart),
      contentPadding: const EdgeInsets.fromLTRB(0, 16, 0, 0),
      content: SizedBox(
        width: 380,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Flexible(
              child: SizedBox(
                height: math.min(_bodies.length * 56.0, 336),
                child: ListView(
                  itemExtent: 56,
                  children: [
                    for (final b in _bodies)
                      ListTile(
                        key: Key('addPart-$b'),
                        contentPadding: const EdgeInsets.only(left: 24, right: 12),
                        leading: CircleAvatar(radius: 10, backgroundColor: colourOf(s.displayColour(b))),
                        title: Text(s.nameOf(b), overflow: TextOverflow.ellipsis),
                        onTap: () => setState(() => _count[b] = _count[b]! + 1),
                        trailing: Row(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            IconButton(
                              key: Key('fewer-$b'),
                              tooltip: l.fewerOf(s.nameOf(b)),
                              icon: const Icon(Icons.remove),
                              onPressed: _count[b] == 0 ? null : () => setState(() => _count[b] = _count[b]! - 1),
                            ),
                            SizedBox(width: 24, child: Text('${_count[b]}', textAlign: TextAlign.center)),
                            IconButton(
                              key: Key('more-$b'),
                              tooltip: l.moreOf(s.nameOf(b)),
                              icon: const Icon(Icons.add),
                              onPressed: _count[b]! >= 100 ? null : () => setState(() => _count[b] = _count[b]! + 1),
                            ),
                          ],
                        ),
                      ),
                  ],
                ),
              ),
            ),
            const Divider(height: 1),
            ListTile(
              key: const Key('addPartFromFile'),
              contentPadding: const EdgeInsets.symmetric(horizontal: 24),
              leading: const Icon(Icons.file_open_outlined),
              title: Text(l.partFromFile),
              subtitle: Text(l.partFromFileNote),
              onTap: () => Navigator.of(context).pop(const <int>[]),
            ),
          ],
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('addPartsGo'),
          onPressed: n == 0
              ? null
              : () => Navigator.of(context).pop([
                  for (final b in _bodies)
                    for (var i = 0; i < _count[b]!; i++) b,
                ]),
          child: Text(l.add),
        ),
      ],
    );
  }
}

/// Starts a mate; says so if that can't be.
void startMate(BuildContext context, PartController part) {
  try {
    part.assembly.start(AppLocalizations.of(context).opAddMate);
  } on Object catch (e) {
    showError(context, e);
  }
}

/// In the view: what can be done with the selected parts, and what an empty assembly needs.
class AssemblyOffers extends StatelessWidget {
  const AssemblyOffers({super.key, required this.part});

  final PartController part;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return ListenableBuilder(
      listenable: Listenable.merge([part, part.assembly, part.session]),
      builder: (context, _) {
        final s = part.session, doc = s.document;
        if (part.assembly.active || doc.isDisposed || s.assembly == 0) return const SizedBox();
        final parts = [
          for (final id in s.selection)
            if (doc.entityType(id) == 'instance') id,
        ];
        final one = parts.length == 1 && part.shapes.length < 2 ? parts.single : 0;
        final fixed = one != 0 && doc.getBool(one, 'fixed');
        return Wrap(
          spacing: 8,
          runSpacing: 4,
          crossAxisAlignment: WrapCrossAlignment.center,
          children: [
            if (part.assembly.offered != null || one != 0 && part.shapes.isNotEmpty)
              ActionChip(
                key: const Key('offerMate'),
                avatar: const Icon(Icons.link),
                label: Text(l.mate),
                onPressed: () => startMate(context, part),
              ),
            if (one != 0)
              ActionChip(
                key: const Key('offerFix'),
                avatar: Icon(fixed ? Icons.lock_open_outlined : Icons.lock_outline),
                label: Text(fixed ? l.unfixPart : l.fixPart),
                onPressed: () => _setFixed(context, s, one, !fixed),
              ),
            if (one != 0 && !fixed) Card(child: Padding(padding: const EdgeInsets.all(8), child: Text(l.dragPartHint))),
          ],
        );
      },
    );
  }
}

void _guard(BuildContext context, void Function() edit) {
  try {
    edit();
  } on Object catch (e) {
    showError(context, e);
  }
}

void _setFixed(BuildContext context, DocumentSession s, int instance, bool on) {
  final l = AppLocalizations.of(context);
  _guard(context, () => s.edit(on ? l.fixPart : l.unfixPart, () => s.document.setBool(instance, 'fixed', on)));
}

/// While a mate is picked or changed.
class MateBar extends StatelessWidget {
  const MateBar({super.key, required this.part});

  final PartController part;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([part, part.assembly]),
    builder: (context, _) =>
        part.assembly.active && !part.session.document.isDisposed ? _bar(context) : const SizedBox(),
  );

  Widget _bar(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final e = part.assembly, s = part.session, doc = s.document;
    final picking = e.mate == 0;
    final message = switch (e.problem) {
      MatePick.samePart => l.mateSamePart,
      MatePick.noAxis => l.mateNoAxis,
      MatePick.notAlike => l.mateNotAlike,
      null => picking ? '' : part.state.assemblies[s.assembly]?.problems[e.mate] ?? '',
    };
    return Material(
      key: const Key('mateBar'),
      color: theme.colorScheme.surfaceContainer,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 8, 8, 12),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Expanded(
                  child: Text(
                    picking ? (e.hasFirst ? l.matePickSecond : l.matePickFirst) : matedParts(s, e.mate),
                    key: const Key('matePrompt'),
                    style: theme.textTheme.titleSmall,
                    maxLines: 3,
                    overflow: TextOverflow.ellipsis,
                  ),
                ),
                TextButton(key: const Key('mateCancel'), onPressed: e.cancel, child: Text(l.cancel)),
                if (!picking) ...[
                  const SizedBox(width: 8),
                  FilledButton(
                    key: const Key('mateDone'),
                    onPressed: () {
                      // What is still being typed counts: its field takes it when it loses the focus.
                      FocusManager.instance.primaryFocus?.unfocus();
                      scheduleMicrotask(e.done);
                    },
                    child: Text(l.featureDone),
                  ),
                ],
              ],
            ),
            if (message.isNotEmpty)
              Padding(
                padding: const EdgeInsets.only(top: 4),
                child: Text(
                  message,
                  key: const Key('mateMessage'),
                  style: theme.textTheme.bodySmall?.copyWith(color: theme.colorScheme.error),
                ),
              ),
            if (!picking)
              Padding(
                padding: const EdgeInsets.only(top: 8),
                child: Wrap(
                  spacing: 12,
                  runSpacing: 8,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    for (final k in e.kindsOf(e.mate))
                      ChoiceChip(
                        key: Key('mate-${k.name}'),
                        showCheckmark: false,
                        avatar: Icon(mateIcon(k)),
                        label: Text(mateLabel(l, k)),
                        selected: _kindOf(doc, e.mate) == k,
                        onSelected: (_) => _guard(context, () => e.change(() => doc.setString(e.mate, 'kind', k.name))),
                      ),
                    FilterChip(
                      key: const Key('mate-flip'),
                      label: Text(l.mateFlip),
                      selected: doc.getBool(e.mate, 'flip'),
                      onSelected: (on) => _guard(context, () => e.change(() => doc.setBool(e.mate, 'flip', on))),
                    ),
                    if (_kindOf(doc, e.mate) != MateKind.axis)
                      SizedBox(
                        width: 150,
                        child: NumberPropField(session: s, id: e.mate, prop: 'offset', label: l.mateOffset, change: e.change),
                      ),
                  ],
                ),
              ),
          ],
        ),
      ),
    );
  }
}

enum _Action { edit, open, fix, duplicate, rename, suppress, delete }

/// The assembly's parts and mates.
class AssemblyTree extends StatelessWidget {
  const AssemblyTree({super.key, required this.session, required this.part, required this.workspace, this.onEdit});

  final DocumentSession session;
  final PartController part;
  final Workspace workspace;

  /// Called when something goes on in the view (a sheet over it closes).
  final VoidCallback? onEdit;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([session, part, part.assembly]),
    builder: (context, _) => session.document.isDisposed || session.assembly == 0 ? const SizedBox() : _tree(context),
  );

  Widget _tree(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session, doc = s.document;
    final parts = doc.listIn('instance', s.assembly), mates = doc.listIn('mate', s.assembly);
    Widget heading(String text) => Padding(
      padding: const EdgeInsets.fromLTRB(16, 12, 16, 4),
      child: Text(text, style: Theme.of(context).textTheme.labelMedium),
    );
    return ListView(
      key: const Key('assemblyTree'),
      children: [
        heading(l.assemblyParts),
        if (parts.isEmpty) Padding(padding: const EdgeInsets.fromLTRB(16, 4, 16, 8), child: Text(l.assemblyEmpty)),
        for (final id in parts) _part(context, l, id),
        Padding(
          padding: const EdgeInsets.fromLTRB(12, 4, 12, 8),
          child: OutlinedButton.icon(
            key: const Key('treeAddPart'),
            icon: const Icon(Icons.add),
            label: Text(l.addPart),
            onPressed: () => unawaited(addParts(context, workspace, s)),
          ),
        ),
        if (mates.isNotEmpty) heading(l.mates),
        for (final id in mates) _mate(context, l, id),
      ],
    );
  }

  PopupMenuItem<_Action> _item(_Action a, String text) =>
      PopupMenuItem(key: Key('assembly-${a.name}'), value: a, child: Text(text));

  Widget _part(BuildContext context, AppLocalizations l, int id) {
    final s = session, doc = s.document;
    final on = doc.getBool(id, 'visible'), fixed = doc.getBool(id, 'fixed'), name = s.nameOf(id);
    final body = doc.getRef(id, 'body').id;
    final missing = !part.busy && !doc.partBusy && !part.state.bodies.contains(body);
    return RowMenu(
      child: ListTile(
      key: Key('instance-$id'),
      contentPadding: const EdgeInsets.only(left: 16, right: 4),
      selected: s.selection.contains(id),
      leading: CircleAvatar(radius: 10, backgroundColor: colourOf(s.displayColour(id))),
      title: Text(name, overflow: TextOverflow.ellipsis),
      subtitle: missing
          ? Text(l.partNoSolid(s.nameOf(body)), style: TextStyle(color: Theme.of(context).colorScheme.error))
          : Text(freedomText(l, s, part.state, id)),
      onTap: () => s.selected = id,
      trailing: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          IconButton(
            key: Key('visible-$id'),
            visualDensity: VisualDensity.compact,
            tooltip: on ? l.opHide(name) : l.opShow(name),
            icon: Icon(on ? Icons.visibility_outlined : Icons.visibility_off_outlined),
            onPressed: () =>
                _guard(context, () => s.edit(on ? l.opHide(name) : l.opShow(name), () => doc.setBool(id, 'visible', !on))),
          ),
          PopupMenuButton<_Action>(
            key: Key('instance-menu-$id'),
            tooltip: l.stepMenu(name),
            onSelected: (a) => unawaited(_act(context, a, id)),
            itemBuilder: (_) => [
              _item(_Action.open, l.openBody),
              _item(_Action.fix, fixed ? l.unfixPart : l.fixPart),
              _item(_Action.duplicate, l.duplicatePart),
              _item(_Action.rename, l.rename),
              _item(_Action.delete, l.delete),
            ],
          ),
        ],
      ),
      ),
    );
  }

  Widget _mate(BuildContext context, AppLocalizations l, int id) {
    final s = session, doc = s.document;
    final kind = _kindOf(doc, id), off = doc.getBool(id, 'suppressed');
    final problem = off ? '' : part.state.assemblies[s.assembly]?.problems[id] ?? '';
    final colour = problem.isNotEmpty
        ? Theme.of(context).colorScheme.error
        : off
        ? Theme.of(context).disabledColor
        : null;
    return RowMenu(
      child: ListTile(
      key: Key('mate-row-$id'),
      contentPadding: const EdgeInsets.only(left: 16, right: 4),
      selected: s.selected == id || part.assembly.mate == id,
      leading: Icon(problem.isNotEmpty ? Icons.error_outline : mateIcon(kind), color: colour),
      title: Text(matedParts(s, id), overflow: TextOverflow.ellipsis, style: TextStyle(color: colour)),
      subtitle: Text(
        problem.isNotEmpty ? problem : off ? '${mateLabel(l, kind)} · ${l.stepSuppressed}' : mateLabel(l, kind),
        key: Key('mate-message-$id'),
        style: problem.isEmpty ? null : TextStyle(color: colour),
      ),
      onTap: () => s.selected = id,
      trailing: PopupMenuButton<_Action>(
        key: Key('mate-menu-$id'),
        tooltip: l.stepMenu(matedParts(s, id)),
        onSelected: (a) => unawaited(_act(context, a, id)),
        itemBuilder: (_) => [
          if (!off) _item(_Action.edit, l.editMate),
          _item(_Action.suppress, off ? l.unsuppress : l.suppress),
          _item(_Action.delete, l.delete),
        ],
      ),
      ),
    );
  }

  Future<void> _act(BuildContext context, _Action action, int id) async {
    final l = AppLocalizations.of(context);
    final s = session, doc = s.document;
    if (!doc.exists(id)) return;
    final mate = doc.entityType(id) == 'mate', name = mate ? l.mate : s.nameOf(id);
    switch (action) {
      case _Action.edit:
        part.assembly.open(id, l.opEditMate);
        onEdit?.call();
      case _Action.open:
        final body = doc.getRef(id, 'body').id;
        s
          ..assembly = 0
          ..selected = body;
      case _Action.fix:
        _setFixed(context, s, id, !doc.getBool(id, 'fixed'));
      case _Action.duplicate:
        _guard(context, () => s.addParts(l.duplicatePart, [doc.getRef(id, 'body').id]));
      case _Action.rename:
        final text = await askText(context, title: l.rename, initial: name, action: l.rename);
        if (text != null && text != name && doc.exists(id) && context.mounted) {
          _guard(context, () => s.rename(l.opRename, id, text));
        }
      case _Action.suppress:
        final off = !doc.getBool(id, 'suppressed');
        _guard(
          context,
          () => s.edit(off ? l.opSuppress(name) : l.opUnsuppress(name), () => doc.setBool(id, 'suppressed', off)),
        );
      case _Action.delete:
        _guard(context, () => s.remove(l.opDelete(name), id));
    }
  }
}

/// The properties of the selected part or mate of an assembly.
class AssemblyProperties extends StatelessWidget {
  const AssemblyProperties({super.key, required this.session, required this.part, this.onEdit});

  final DocumentSession session;
  final PartController part;
  final VoidCallback? onEdit;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([session, part]),
    builder: (context, _) {
      final l = AppLocalizations.of(context);
      final s = session;
      if (s.document.isDisposed) return const SizedBox();
      final id = s.selected;
      return ListView(
        key: const Key('propertiesPanel'),
        padding: const EdgeInsets.all(16),
        children: switch (id == null ? '' : s.document.entityType(id)) {
          'mate' => _mate(context, l, id!),
          'instance' => _instance(context, l, id!),
          // Also a body from a file, until it is one of the parts.
          _ => [Text(l.nothingSelected, key: const Key('nothingSelected'))],
        },
      );
    },
  );

  List<Widget> _mate(BuildContext context, AppLocalizations l, int id) {
    final s = session, doc = s.document;
    return [
      Text(mateLabel(l, _kindOf(doc, id)), style: Theme.of(context).textTheme.labelMedium),
      const SizedBox(height: 8),
      Text(matedParts(s, id)),
      const SizedBox(height: 12),
      if (_kindOf(doc, id) != MateKind.axis) NumberPropField(session: s, id: id, prop: 'offset', label: l.mateOffset),
      Align(
        alignment: AlignmentDirectional.centerStart,
        child: OutlinedButton.icon(
          key: Key('editMate-$id'),
          icon: const Icon(Icons.edit_outlined),
          label: Text(l.editMate),
          onPressed: () {
            part.assembly.open(id, l.opEditMate);
            onEdit?.call();
          },
        ),
      ),
    ];
  }

  List<Widget> _instance(BuildContext context, AppLocalizations l, int id) {
    final s = session, doc = s.document;
    final own = doc.getColour(id, 'colour');
    final place = Placement.of(doc.getNumbers(id, 'place'));
    final angles = place.angles;
    void put(String label, Placement to) => s.edit(l.opChange(label), () => doc.setNumbers(id, 'place', to.numbers));
    double read(String text, ExprExpect expect) =>
        (expect == ExprExpect.length ? parseLength(text, s.units) : double.tryParse(text)) ??
        AiocadCore.instance!.evaluate(text, document: doc, expect: expect).value;
    Widget row(String prop, String label, List<double> v, String Function(double) show, String? suffix, ExprExpect expect,
            Placement Function(List<double>) make) =>
        Row(
          children: [
            for (final (i, axis) in const ['X', 'Y', 'Z'].indexed) ...[
              if (i > 0) const SizedBox(width: 8),
              Expanded(
                child: ValueField(
                  key: Key('prop-$prop-${axis.toLowerCase()}-$id'),
                  label: '$label $axis',
                  value: show(v[i]),
                  suffix: suffix,
                  numeric: true,
                  onCommit: (text) => put(label, make([...v]..[i] = read(text, expect))),
                ),
              ),
            ],
          ],
        );
    return [
      Text(l.partOf(s.nameOf(doc.getRef(id, 'body').id)), style: Theme.of(context).textTheme.labelMedium),
      const SizedBox(height: 8),
      ValueField(
        key: Key('prop-name-$id'),
        label: l.propName,
        value: s.nameOf(id),
        onCommit: (v) => s.rename(l.opRename, id, v),
      ),
      if (freedomText(l, s, part.state, id) case final text when text.isNotEmpty)
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 4),
          child: Text(text, key: Key('freedom-$id')),
        ),
      SwitchListTile(
        key: Key('prop-fixed-$id'),
        contentPadding: EdgeInsets.zero,
        title: Text(l.fixPart),
        subtitle: Text(l.fixPartNote),
        value: doc.getBool(id, 'fixed'),
        onChanged: (on) => _setFixed(context, s, id, on),
      ),
      ListTile(
        key: Key('prop-colour-$id'),
        contentPadding: EdgeInsets.zero,
        title: Text(l.propColour),
        subtitle: Text(own.isByLayer ? l.colourOfBody : l.ownColour),
        trailing: CircleAvatar(radius: 14, backgroundColor: colourOf(s.displayColour(id))),
        onTap: () async {
          final c = await pickColour(context, current: own, allowByLayer: true, byLayerLabel: l.colourOfBody);
          if (c != null && c != own && doc.exists(id) && context.mounted) {
            _guard(context, () => s.setColour(l.opColour, id, c));
          }
        },
      ),
      const SizedBox(height: 8),
      row('at', l.propPosition, [place.at.x, place.at.y, place.at.z], (v) => formatLength(v, s.units), unitSuffix(s.units),
          ExprExpect.length, (v) => Placement((x: v[0], y: v[1], z: v[2]), place.turn)),
      row('turn', l.propTurn, [angles.x, angles.y, angles.z], (v) => formatNumber(v), '°', ExprExpect.angle,
          (v) => Placement.turned(place.at, (x: v[0], y: v[1], z: v[2]))),
      Text(l.placeNote, style: Theme.of(context).textTheme.bodySmall),
    ];
  }
}
