// SPDX-License-Identifier: GPL-3.0-or-later
// The assemblies and sheets of a document: tabs below the drawing (on phones a list), and making,
// renaming, copying, ordering and deleting them.
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../part/assembly_ui.dart' show newAssembly;
import '../plan/floors.dart';
import '../ui/gestures.dart';
import '../ui/dialogs.dart';

String titleBlockLabel(AppLocalizations l, String title) => switch (title) {
  '' => l.titleBlockNone,
  'iso-large' => l.titleBlockIsoLarge,
  'iso-small' => l.titleBlockIsoSmall,
  'us-large' => l.titleBlockUsLarge,
  'us-small' => l.titleBlockUsSmall,
  _ => title,
};

/// The built-in title blocks, none, and the document's own blocks with fields.
List<(String, String)> titleBlockChoices(AppLocalizations l, AiocadDocument doc, SheetsInfo info) {
  final withFields = {for (final f in doc.list('field')) doc.getRef(f, 'owner').id};
  return [
    for (final t in info.titleBlocks) (t, titleBlockLabel(l, t)),
    for (final b in doc.list('block'))
      if (withFields.contains(b) && !doc.getString(b, 'source').startsWith('title:')) ('#$b', doc.entityName(b)),
    ('', l.titleBlockNone),
  ];
}

/// "Model", the assemblies and the sheets.
class SheetTabs extends StatelessWidget {
  const SheetTabs({super.key, required this.session, required this.phone});

  final DocumentSession session;
  final bool phone;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final sheets = s.document.sheetsInfo.sheets;
    final assemblies = s.assemblies;
    final shown = s.sheet != 0 ? s.sheet : s.assembly;
    final scheme = Theme.of(context).colorScheme;
    // The floors belong to the drawing: in Plan always, in Draft once there are any.
    final floors =
        s.mode.is2d && s.sheet == 0 && (s.mode == WorkMode.plan || s.document.list('level').isNotEmpty)
        ? FloorSwitcher(session: s, phone: phone)
        : null;
    if (phone) {
      if (sheets.isEmpty && assemblies.isEmpty && floors == null) return const SizedBox();
      return Material(
        color: scheme.surfaceContainer,
        child: SizedBox(
          height: 40,
          child: Row(
            children: [
              ?floors,
              if (sheets.isNotEmpty || assemblies.isNotEmpty) Expanded(
                child: TextButton.icon(
                  key: const Key('sheetList'),
                  icon: const Icon(Icons.expand_less),
                  label: Text(shown == 0 ? l.sheetModel : s.nameOf(shown), overflow: TextOverflow.ellipsis),
                  onPressed: () => unawaited(_list(context, sheets)),
                ),
              ),
              if (s.sheet != 0) _SheetMenu(session: s, sheet: s.sheet, sheets: sheets),
              if (s.assembly != 0) _AssemblyMenu(session: s),
            ],
          ),
        ),
      );
    }
    Widget tab(int id, String name, {bool assembly = false}) {
      final on = shown == id;
      return RowMenu(
        before: on || id == 0 ? null : () => _show(id),
        child: Semantics(
        selected: on,
        button: true,
        child: InkWell(
          key: Key('sheetTab-$id'),
          onTap: () => _show(id),
          child: Container(
            padding: EdgeInsets.only(left: 12, right: on && id != 0 ? 0 : 12),
            decoration: BoxDecoration(
              color: on ? scheme.surface : null,
              border: Border(top: BorderSide(color: on ? scheme.primary : Colors.transparent, width: 2)),
            ),
            child: Row(
              children: [
                if (assembly) const Padding(padding: EdgeInsets.only(right: 6), child: Icon(Icons.extension_outlined, size: 16)),
                Text(name),
                if (on && id != 0) assembly ? _AssemblyMenu(session: s) : _SheetMenu(session: s, sheet: id, sheets: sheets),
              ],
            ),
          ),
        ),
        ),
      );
    }

    return Material(
      color: scheme.surfaceContainer,
      child: SizedBox(
        height: 36,
        child: ListView(
          key: const Key('sheetTabs'),
          scrollDirection: Axis.horizontal,
          children: [
            if (floors != null) ...[floors, const VerticalDivider(width: 9, indent: 6, endIndent: 6)],
            tab(0, l.sheetModel),
            for (final id in assemblies) tab(id, s.nameOf(id), assembly: true),
            for (final sheet in sheets) tab(sheet.id, sheet.name),
            if (s.mode == WorkMode.part && s.bodies.isNotEmpty)
              IconButton(
                key: const Key('newAssembly'),
                visualDensity: VisualDensity.compact,
                iconSize: 18,
                tooltip: l.newAssembly,
                icon: const Icon(Icons.extension_outlined),
                onPressed: () => unawaited(newAssembly(context, s)),
              ),
            IconButton(
              key: const Key('newSheet'),
              visualDensity: VisualDensity.compact,
              iconSize: 18,
              tooltip: l.newSheet,
              icon: const Icon(Icons.note_add_outlined),
              onPressed: () => unawaited(newSheet(context, s)),
            ),
          ],
        ),
      ),
    );
  }

  /// The model (0), an assembly or a sheet.
  void _show(int id) {
    if (id != 0 && session.document.entityType(id) == 'assembly') {
      session.assembly = id;
    } else if (id != 0) {
      session.sheet = id;
    } else {
      session
        ..assembly = 0
        ..sheet = 0;
    }
  }

  Future<void> _list(BuildContext context, List<SheetInfo> sheets) async {
    final l = AppLocalizations.of(context);
    final shown = session.sheet != 0 ? session.sheet : session.assembly;
    final picked = await showModalBottomSheet<int>(
      context: context,
      builder: (context) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            for (final (id, name, icon) in [
              (0, l.sheetModel, Icons.view_in_ar_outlined),
              for (final a in session.assemblies) (a, session.nameOf(a), Icons.extension_outlined),
              for (final s in sheets) (s.id, s.name, Icons.description_outlined),
            ])
              ListTile(
                key: Key('sheetTab-$id'),
                leading: Icon(id == shown ? Icons.radio_button_checked : icon),
                title: Text(name),
                onTap: () => Navigator.of(context).pop(id),
              ),
            ListTile(
              key: const Key('newSheet'),
              leading: const Icon(Icons.note_add_outlined),
              title: Text(l.newSheet),
              onTap: () => Navigator.of(context).pop(-1),
            ),
          ],
        ),
      ),
    );
    if (picked == null) return;
    if (picked >= 0) {
      _show(picked);
    } else if (context.mounted) {
      await newSheet(context, session);
    }
  }
}

class _AssemblyMenu extends StatelessWidget {
  const _AssemblyMenu({required this.session});

  final DocumentSession session;

  Future<void> _run(BuildContext context, String what) async {
    final l = AppLocalizations.of(context);
    final s = session, doc = s.document, id = s.assembly;
    try {
      switch (what) {
        case 'rename':
          final name = await askText(context, title: l.renameAssembly, initial: s.nameOf(id), action: l.rename);
          if (name != null && doc.exists(id)) s.rename(l.renameAssembly, id, name);
        case 'delete':
          s.edit(l.deleteAssembly, () => doc.removeEntity(id));
      }
    } on Object catch (e) {
      if (context.mounted) showError(context, e);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return PopupMenuButton<String>(
      key: const Key('assemblyMenu'),
      tooltip: l.assemblyMenu,
      iconSize: 18,
      padding: EdgeInsets.zero,
      icon: const Icon(Icons.arrow_drop_up),
      onSelected: (v) => unawaited(_run(context, v)),
      itemBuilder: (context) => [
        PopupMenuItem(key: const Key('assembly-rename'), value: 'rename', child: Text(l.renameAssembly)),
        PopupMenuItem(key: const Key('assembly-delete'), value: 'delete', child: Text(l.deleteAssembly)),
      ],
    );
  }
}

class _SheetMenu extends StatelessWidget {
  const _SheetMenu({required this.session, required this.sheet, required this.sheets});

  final DocumentSession session;
  final int sheet;
  final List<SheetInfo> sheets;

  Future<void> _run(BuildContext context, String what) async {
    final l = AppLocalizations.of(context);
    final s = session, doc = s.document;
    final at = sheets.indexWhere((e) => e.id == sheet);
    try {
      switch (what) {
        case 'rename':
          final name = await askText(context, title: l.renameSheet, initial: s.nameOf(sheet), action: l.rename);
          if (name != null && doc.exists(sheet)) s.rename(l.renameSheet, sheet, name);
        case 'copy':
          s.sheet = s.edit(l.copySheet, () => doc.copySheet(sheet));
        case 'earlier':
          s.edit(l.moveSheet, () => doc.moveSheet(sheet, before: sheets[at - 1].id));
        case 'later':
          s.edit(
            l.moveSheet,
            () => doc.moveSheet(sheet, before: at + 2 < sheets.length ? sheets[at + 2].id : 0),
          );
        case 'delete':
          s.edit(l.deleteSheet, () => doc.removeEntity(sheet));
      }
    } on Object catch (e) {
      if (context.mounted) showError(context, e);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final at = sheets.indexWhere((e) => e.id == sheet);
    PopupMenuItem<String> item(String value, String label, {bool enabled = true}) =>
        PopupMenuItem(key: Key('sheet-$value'), value: value, enabled: enabled, child: Text(label));
    return PopupMenuButton<String>(
      key: const Key('sheetMenu'),
      tooltip: l.sheetMenu,
      iconSize: 18,
      padding: EdgeInsets.zero,
      icon: const Icon(Icons.arrow_drop_up),
      onSelected: (v) => unawaited(_run(context, v)),
      itemBuilder: (context) => [
        item('rename', l.renameSheet),
        item('copy', l.copySheet),
        item('earlier', l.sheetEarlier, enabled: at > 0),
        item('later', l.sheetLater, enabled: at + 1 < sheets.length),
        item('delete', l.deleteSheet),
      ],
    );
  }
}

/// Asks what a new sheet is like, makes it and shows it.
Future<void> newSheet(BuildContext context, DocumentSession session) async {
  final id = await showDialog<int>(
    context: context,
    builder: (_) => _NewSheetDialog(session: session),
  );
  if (id != null && session.document.exists(id)) session.sheet = id;
}

class _NewSheetDialog extends StatefulWidget {
  const _NewSheetDialog({required this.session});

  final DocumentSession session;

  @override
  State<_NewSheetDialog> createState() => _NewSheetDialogState();
}

class _NewSheetDialogState extends State<_NewSheetDialog> {
  late final SheetsInfo _info = widget.session.document.sheetsInfo;
  final _name = TextEditingController();
  late String _paper, _projection, _title, _content;
  late bool _landscape;
  double _scale = 0;
  late final List<FloorInfo> _floors = widget.session.document.floors;
  late final Set<int> _shown = {for (final f in _floors) f.id};
  bool _busy = false;
  String? _error;

  @override
  void initState() {
    super.initState();
    final s = widget.session, doc = s.document;
    // Like the last one, or by the document's units.
    if (_info.sheets.lastOrNull case final last?) {
      _paper = doc.getString(last.id, 'paper');
      _landscape = doc.getBool(last.id, 'landscape');
      _projection = doc.getString(last.id, 'projection');
      _title = '';
      if (last.title != 0) {
        final block = doc.getRef(last.title, 'block').id;
        final source = doc.getString(block, 'source');
        _title = source.startsWith('title:') ? source.substring(6) : '#$block';
      }
    } else {
      final us = s.units == 'in' || s.units == 'ft-in';
      _paper = us ? 'ANSI-B' : 'A3';
      _landscape = true;
      _projection = us ? 'third' : 'first';
      _title = us ? 'us-large' : 'iso-large';
    }
    _content = s.assembly != 0
        ? 'assembly:${s.assembly}'
        : s.mode == WorkMode.part && s.bodies.isNotEmpty
        ? 'part'
        : _hasDrawing
        ? 'model'
        : s.bodies.isNotEmpty
        ? 'part'
        : '';
  }

  bool get _hasDrawing {
    final doc = widget.session.document;
    return planTypes.any((t) => doc.list(t).isNotEmpty) ||
        doc.floors.any((f) => draftTypes.any((t) => doc.listIn(t, f.id).isNotEmpty));
  }

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  Future<void> _make() async {
    final l = AppLocalizations.of(context);
    final s = widget.session, doc = s.document;
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      final assembly = _content.startsWith('assembly:') ? int.parse(_content.substring(9)) : 0;
      // The views are placed by the size of the solids.
      while ((_content == 'part' || assembly != 0) && doc.partBusy) {
        await Future<void>.delayed(const Duration(milliseconds: 50));
        if (!mounted) return;
        if (doc.isDisposed) return Navigator.of(context).pop();
      }
      final id = s.edit(
        l.newSheet,
        () => doc.addSheet(
          name: _name.text.trim(),
          paper: _paper,
          landscape: _landscape,
          projection: _projection,
          title: _title,
          content: assembly != 0 ? 'part' : _content,
          assembly: assembly,
          scale: _content.isEmpty ? 0 : _scale,
          floors: [
            for (final f in _floors)
              if (_shown.contains(f.id)) f.id,
          ],
        ),
      );
      Navigator.of(context).pop(id);
    } on AiocadCoreException catch (e) {
      setState(() {
        _busy = false;
        _error = e.message;
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = widget.session;
    Widget choice<T>(String key, String label, T value, List<(T, String)> items, ValueChanged<T> set) => Padding(
      padding: const EdgeInsets.only(bottom: 12),
      child: DropdownButtonFormField<T>(
        key: Key('sheet-$key'),
        initialValue: value,
        isExpanded: true,
        decoration: InputDecoration(labelText: label, isDense: true),
        items: [
          for (final (v, name) in items)
            DropdownMenuItem(value: v, child: Text(name, overflow: TextOverflow.ellipsis)),
        ],
        onChanged: _busy ? null : (v) => setState(() => set(v as T)),
      ),
    );
    return AlertDialog(
      title: Text(l.newSheet),
      scrollable: true,
      content: SizedBox(
        width: 360,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            TextField(
              key: const Key('sheet-name'),
              controller: _name,
              decoration: InputDecoration(labelText: l.propName, hintText: l.sheetNameHint, isDense: true),
            ),
            const SizedBox(height: 12),
            choice('content', l.sheetContent, _content, [
              if (s.bodies.isNotEmpty) ('part', l.sheetContentPart),
              for (final a in s.assemblies) ('assembly:$a', l.sheetContentAssembly(s.nameOf(a))),
              if (_hasDrawing) ('model', l.sheetContentModel),
              ('', l.sheetContentNone),
            ], (v) => _content = v),
            if (_content == 'model' && _floors.length > 1)
              InputDecorator(
                decoration: InputDecoration(labelText: l.sheetFloors, isDense: true, border: InputBorder.none),
                child: Wrap(
                  spacing: 6,
                  children: [
                    for (final f in _floors)
                      FilterChip(
                        key: Key('sheet-floor-${f.id}'),
                        label: Text(f.name),
                        selected: _shown.contains(f.id),
                        // One at least: a sheet of no floor is an empty sheet.
                        onSelected: _busy
                            ? null
                            : (on) => setState(() {
                                on ? _shown.add(f.id) : _shown.remove(f.id);
                                if (_shown.isEmpty) _shown.add(f.id);
                              }),
                      ),
                  ],
                ),
              ),
            choice('paper', l.sheetPaper, _paper, [for (final p in _info.papers) (p, p)], (v) => _paper = v),
            choice('landscape', l.sheetOrientation, _landscape, [
              (true, l.sheetLandscape),
              (false, l.sheetPortrait),
            ], (v) => _landscape = v),
            if (_content.isNotEmpty)
              choice('scale', l.sheetScale, _scale, [
                (0.0, l.sheetScaleFit),
                for (final k in _info.scales) (k, formatScale(k)),
              ], (v) => _scale = v),
            choice('projection', l.sheetProjection, _projection, [
              ('first', l.projectionFirst),
              ('third', l.projectionThird),
            ], (v) => _projection = v),
            choice('title', l.sheetTitleBlock, _title, titleBlockChoices(l, s.document, _info), (v) => _title = v),
            if (_error case final e?)
              Text(e, key: const Key('sheetError'), style: TextStyle(color: Theme.of(context).colorScheme.error)),
          ],
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('sheetCreate'),
          onPressed: _busy ? null : () => unawaited(_make()),
          child: _busy ? const SizedBox.square(dimension: 18, child: CircularProgressIndicator()) : Text(l.sheetCreate),
        ),
      ],
    );
  }
}
