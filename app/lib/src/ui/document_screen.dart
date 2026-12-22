// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart' show defaultTargetPlatform;
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../model/workspace.dart';
import 'about_screen.dart';
import 'dialogs.dart';
import 'panels.dart';
import 'start_screen.dart';

/// Layout breakpoints (logical pixels): phones below [_tablet], side panels from [_tablet].
const _tablet = 600.0;
const _desktop = 900.0;

bool get _apple => defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.iOS;

/// The editor for the active document: viewport, tools, panels, tabs of open documents.
class DocumentScreen extends StatefulWidget {
  const DocumentScreen({super.key, required this.workspace, required this.session});

  final Workspace workspace;
  final DocumentSession session;

  @override
  State<DocumentScreen> createState() => _DocumentScreenState();
}

class _DocumentScreenState extends State<DocumentScreen> {
  final _viewport = AiocadViewportController();

  Workspace get ws => widget.workspace;
  DocumentSession get s => widget.session;

  @override
  void initState() {
    super.initState();
    _viewport.document = s.document;
    s.addListener(_rebuild);
  }

  @override
  void didUpdateWidget(DocumentScreen old) {
    super.didUpdateWidget(old);
    if (old.session != s) {
      old.session.removeListener(_rebuild);
      s.addListener(_rebuild);
      _viewport.document = s.document;
    }
  }

  @override
  void dispose() {
    s.removeListener(_rebuild);
    _viewport.dispose();
    super.dispose();
  }

  void _rebuild() {
    if (mounted) setState(() {});
  }

  // ------------------------------------------------------------------ commands

  void _addBox() {
    final l = AppLocalizations.of(context);
    try {
      s.addBox(l.opAddBox, l.boxName(s.boxes.length + 1));
    } on Object catch (e) {
      showError(context, e);
    }
  }

  void _deleteSelected() {
    final id = s.selected;
    if (id == null) return;
    try {
      s.remove(AppLocalizations.of(context).opDelete(s.nameOf(id)), id);
    } on Object catch (e) {
      showError(context, e);
    }
  }

  Future<void> _save({bool saveAs = false}) => saveSession(context, ws, s, saveAs: saveAs);

  Future<void> _close() => closeSession(context, ws, s);

  void _newDocument() => ws.newDocument(AppLocalizations.of(context).untitled);

  Future<void> _units() async {
    final l = AppLocalizations.of(context);
    final picked = await showDialog<String>(
      context: context,
      builder: (context) => SimpleDialog(
        title: Text(l.unitsTitle),
        children: [
          for (final u in lengthUnits)
            ListTile(
              key: Key('unit-$u'),
              leading: Icon(u == s.units ? Icons.radio_button_checked : Icons.radio_button_unchecked),
              title: Text(u),
              onTap: () => Navigator.of(context).pop(u),
            ),
        ],
      ),
    );
    if (picked != null && picked != s.units && mounted) {
      try {
        s.setUnits(l.opUnits, picked);
      } on Object catch (e) {
        showError(context, e);
      }
    }
  }

  Future<void> _exportCopy() async {
    try {
      await ws.exportCopy(s, AppLocalizations.of(context).saving);
    } on Object catch (e) {
      if (mounted) showError(context, e);
    }
  }

  Future<void> _switchDocument() async {
    final picked = await showModalBottomSheet<DocumentSession>(
      context: context,
      builder: (context) => ListView(
        shrinkWrap: true,
        children: [
          for (final o in ws.sessions)
            ListTile(
              leading: Icon(o == s ? Icons.radio_button_checked : Icons.description_outlined),
              title: Text(o.isDirty ? '${o.title} •' : o.title),
              onTap: () => Navigator.of(context).pop(o),
            ),
        ],
      ),
    );
    if (picked != null) ws.activate(picked);
  }

  void _showSheet(Widget Function(BuildContext) body) {
    showModalBottomSheet<void>(
      context: context,
      isScrollControlled: true,
      showDragHandle: true,
      builder: (context) => DraggableScrollableSheet(
        expand: false,
        initialChildSize: 0.5,
        maxChildSize: 0.9,
        builder: (context, scroll) => ListenableBuilder(
          listenable: s,
          builder: (context, _) => PrimaryScrollController(controller: scroll, child: body(context)),
        ),
      ),
    );
  }

  // ------------------------------------------------------------------ layout

  /// Undo, redo and delete give way to a focused text field (its own undo, and Backspace while
  /// typing must not delete the selected box); the rest work everywhere.
  Map<ShortcutActivator, Intent> _shortcuts() {
    SingleActivator key(LogicalKeyboardKey k, {bool shift = false}) =>
        SingleActivator(k, control: !_apple, meta: _apple, shift: shift);
    return {
      key(LogicalKeyboardKey.keyZ): _Command(s.undo, yieldsToText: true),
      key(LogicalKeyboardKey.keyZ, shift: true): _Command(s.redo, yieldsToText: true),
      if (!_apple) key(LogicalKeyboardKey.keyY): _Command(s.redo, yieldsToText: true),
      key(LogicalKeyboardKey.keyS): _Command(() => unawaited(_save())),
      key(LogicalKeyboardKey.keyS, shift: true): _Command(() => unawaited(_save(saveAs: true))),
      key(LogicalKeyboardKey.keyO): _Command(() => unawaited(openDocument(context, ws))),
      key(LogicalKeyboardKey.keyN): _Command(_newDocument),
      key(LogicalKeyboardKey.keyW): _Command(() => unawaited(_close())),
      const SingleActivator(LogicalKeyboardKey.delete): _Command(_deleteSelected, yieldsToText: true),
      const SingleActivator(LogicalKeyboardKey.backspace): _Command(_deleteSelected, yieldsToText: true),
    };
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return LayoutBuilder(
      builder: (context, constraints) {
        final width = constraints.maxWidth;
        final phone = width < _tablet;
        final panelWidth = width >= _desktop ? 340.0 : 300.0;
        final mobileStorage = ws.services.dialogs.savesInAppStorage;

        final body = Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (!phone) _DocumentTabs(workspace: ws, onNew: _newDocument, onClose: (o) => closeSession(context, ws, o)),
            if (phone)
              Padding(
                padding: const EdgeInsets.fromLTRB(8, 4, 8, 4),
                child: Center(child: ModeSwitcher(compact: true)),
              ),
            Expanded(
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  if (!phone) _ToolRail(onBox: _addBox),
                  Expanded(
                    child: _ViewportPane(controller: _viewport, session: s),
                  ),
                  if (!phone)
                    SizedBox(
                      width: panelWidth,
                      child: Material(
                        elevation: 1,
                        child: SidePanels(session: s, workspace: ws),
                      ),
                    ),
                ],
              ),
            ),
          ],
        );

        return Shortcuts(
          shortcuts: _shortcuts(),
          child: Actions(
            actions: {_Command: _CommandAction()},
            // A scope, so a text field that loses focus hands it back here and the shortcuts keep working.
            child: FocusScope(
              autofocus: true,
              child: Scaffold(
                appBar: AppBar(
                  leading: IconButton(tooltip: l.home, icon: const Icon(Icons.home_outlined), onPressed: ws.showHome),
                  title: Text(
                    s.isDirty ? '${s.title} •' : s.title,
                    key: const Key('documentTitle'),
                    overflow: TextOverflow.ellipsis,
                  ),
                  actions: [
                    if (!phone) const Padding(padding: EdgeInsets.symmetric(horizontal: 8), child: ModeSwitcher()),
                    IconButton(
                      key: const Key('undo'),
                      tooltip: s.document.canUndo ? l.undoWhat(s.document.undoLabel) : l.undo,
                      icon: const Icon(Icons.undo),
                      onPressed: s.document.canUndo ? s.undo : null,
                    ),
                    IconButton(
                      key: const Key('redo'),
                      tooltip: s.document.canRedo ? l.redoWhat(s.document.redoLabel) : l.redo,
                      icon: const Icon(Icons.redo),
                      onPressed: s.document.canRedo ? s.redo : null,
                    ),
                    IconButton(
                      key: const Key('save'),
                      tooltip: l.save,
                      icon: const Icon(Icons.save_outlined),
                      onPressed: _save,
                    ),
                    PopupMenuButton<String>(
                      key: const Key('menu'),
                      tooltip: l.more,
                      onSelected: (v) {
                        switch (v) {
                          case 'new':
                            _newDocument();
                          case 'open':
                            unawaited(openDocument(context, ws));
                          case 'saveAs':
                            unawaited(_save(saveAs: true));
                          case 'export':
                            unawaited(_exportCopy());
                          case 'documents':
                            unawaited(_switchDocument());
                          case 'units':
                            unawaited(_units());
                          case 'fit':
                            _viewport.fitAll();
                          case 'close':
                            unawaited(_close());
                          case 'about':
                            Navigator.of(context).push(
                              MaterialPageRoute<void>(
                                builder: (_) => AboutScreen(workspace: ws, viewport: _viewport),
                              ),
                            );
                        }
                      },
                      itemBuilder: (context) => [
                        PopupMenuItem(value: 'new', child: Text(l.newDocument)),
                        PopupMenuItem(value: 'open', child: Text(mobileStorage ? l.importDocument : l.openDocument)),
                        PopupMenuItem(value: 'saveAs', child: Text(l.saveAs)),
                        if (mobileStorage) PopupMenuItem(value: 'export', child: Text(l.exportCopy)),
                        if (phone && ws.sessions.length > 1)
                          PopupMenuItem(value: 'documents', child: Text(l.switchDocument)),
                        PopupMenuItem(key: const Key('menu-units'), value: 'units', child: Text(l.unitsMenu(s.units))),
                        PopupMenuItem(value: 'fit', child: Text(l.fitView)),
                        PopupMenuItem(key: const Key('menu-close'), value: 'close', child: Text(l.closeDocument)),
                        PopupMenuItem(value: 'about', child: Text(l.about)),
                      ],
                    ),
                  ],
                ),
                body: body,
                bottomNavigationBar: phone
                    ? _PhoneBar(
                        onBox: _addBox,
                        onObjects: () => _showSheet((_) => ObjectsPanel(session: s)),
                        onProperties: () => _showSheet((_) => PropertiesPanel(session: s)),
                        onLayers: () => _showSheet((_) => LayersPanel(session: s)),
                      )
                    : null,
              ),
            ),
          ),
        );
      },
    );
  }
}

class _Command extends Intent {
  const _Command(this.run, {this.yieldsToText = false});

  final VoidCallback run;
  final bool yieldsToText;
}

/// Disabled (so the key goes on to the text field) when [_Command.yieldsToText] and a text field
/// has focus.
class _CommandAction extends Action<_Command> {
  @override
  bool isEnabled(_Command intent) => !(intent.yieldsToText && _editingText());

  @override
  Object? invoke(_Command intent) {
    intent.run();
    return null;
  }

  static bool _editingText() {
    final context = FocusManager.instance.primaryFocus?.context;
    return context != null &&
        (context.widget is EditableText || context.findAncestorWidgetOfExactType<EditableText>() != null);
  }
}

/// Part / Draft / Plan. Only Part exists in M1; the others are visibly disabled until their
/// milestones (no-placeholder rule).
class ModeSwitcher extends StatelessWidget {
  const ModeSwitcher({super.key, this.compact = false});

  final bool compact;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return SegmentedButton<String>(
      key: const Key('modes'),
      showSelectedIcon: false,
      style: compact ? const ButtonStyle(visualDensity: VisualDensity.compact) : null,
      segments: [
        ButtonSegment(value: 'part', icon: const Icon(Icons.view_in_ar_outlined), label: Text(l.modePart)),
        ButtonSegment(
          value: 'draft',
          icon: const Icon(Icons.architecture),
          label: Text(compact ? l.modeDraft : l.modeLater(l.modeDraft, 'M2')),
          tooltip: l.arrivesIn(l.modeDraft, 'M2'),
          enabled: false,
        ),
        ButtonSegment(
          value: 'plan',
          icon: const Icon(Icons.home_work_outlined),
          label: Text(compact ? l.modePlan : l.modeLater(l.modePlan, 'M3')),
          tooltip: l.arrivesIn(l.modePlan, 'M3'),
          enabled: false,
        ),
      ],
      selected: const {'part'},
      onSelectionChanged: (_) {},
    );
  }
}

class _DocumentTabs extends StatelessWidget {
  const _DocumentTabs({required this.workspace, required this.onNew, required this.onClose});

  final Workspace workspace;
  final VoidCallback onNew;
  final void Function(DocumentSession) onClose;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    return Material(
      color: scheme.surfaceContainer,
      child: SizedBox(
        height: 40,
        child: Row(
          children: [
            Expanded(
              child: ListView(
                scrollDirection: Axis.horizontal,
                children: [
                  for (final o in workspace.sessions)
                    Semantics(
                      selected: o == workspace.active,
                      button: true,
                      child: InkWell(
                        onTap: () => workspace.activate(o),
                        child: Container(
                          padding: const EdgeInsets.only(left: 12),
                          decoration: BoxDecoration(
                            color: o == workspace.active ? scheme.surface : null,
                            border: Border(
                              bottom: BorderSide(
                                color: o == workspace.active ? scheme.primary : Colors.transparent,
                                width: 2,
                              ),
                            ),
                          ),
                          child: Row(
                            children: [
                              Text(o.isDirty ? '${o.title} •' : o.title),
                              IconButton(
                                visualDensity: VisualDensity.compact,
                                iconSize: 16,
                                tooltip: l.closeWhat(o.title),
                                icon: const Icon(Icons.close),
                                onPressed: () => onClose(o),
                              ),
                            ],
                          ),
                        ),
                      ),
                    ),
                ],
              ),
            ),
            IconButton(tooltip: l.newDocument, icon: const Icon(Icons.add), onPressed: onNew),
          ],
        ),
      ),
    );
  }
}

class _ToolRail extends StatelessWidget {
  const _ToolRail({required this.onBox});

  final VoidCallback onBox;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return Material(
      color: Theme.of(context).colorScheme.surfaceContainerLow,
      child: SizedBox(
        width: 72,
        child: Column(
          children: [
            const SizedBox(height: 8),
            _ToolButton(
              key: const Key('addBox'),
              icon: Icons.check_box_outline_blank,
              label: l.toolBox,
              tooltip: l.toolBoxTip,
              onPressed: onBox,
            ),
          ],
        ),
      ),
    );
  }
}

class _ToolButton extends StatelessWidget {
  const _ToolButton({
    super.key,
    required this.icon,
    required this.label,
    required this.tooltip,
    required this.onPressed,
  });

  final IconData icon;
  final String label;
  final String tooltip;
  final VoidCallback? onPressed;

  @override
  Widget build(BuildContext context) {
    return Tooltip(
      message: tooltip,
      child: InkWell(
        onTap: onPressed,
        borderRadius: BorderRadius.circular(12),
        child: Padding(
          padding: const EdgeInsets.symmetric(vertical: 8, horizontal: 4),
          child: Column(
            children: [
              Icon(icon),
              const SizedBox(height: 4),
              Text(label, style: Theme.of(context).textTheme.labelSmall),
            ],
          ),
        ),
      ),
    );
  }
}

class _PhoneBar extends StatelessWidget {
  const _PhoneBar({required this.onBox, required this.onObjects, required this.onProperties, required this.onLayers});

  final VoidCallback onBox;
  final VoidCallback onObjects;
  final VoidCallback onProperties;
  final VoidCallback onLayers;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return BottomAppBar(
      height: 72,
      padding: const EdgeInsets.symmetric(horizontal: 8),
      child: Row(
        mainAxisAlignment: MainAxisAlignment.spaceAround,
        children: [
          _ToolButton(
            key: const Key('addBox'),
            icon: Icons.check_box_outline_blank,
            label: l.toolBox,
            tooltip: l.toolBoxTip,
            onPressed: onBox,
          ),
          _ToolButton(
            key: const Key('objectsSheet'),
            icon: Icons.list,
            label: l.objects,
            tooltip: l.objects,
            onPressed: onObjects,
          ),
          _ToolButton(
            key: const Key('propertiesSheet'),
            icon: Icons.tune,
            label: l.properties,
            tooltip: l.properties,
            onPressed: onProperties,
          ),
          _ToolButton(
            key: const Key('layersSheet'),
            icon: Icons.layers_outlined,
            label: l.layers,
            tooltip: l.layers,
            onPressed: onLayers,
          ),
        ],
      ),
    );
  }
}

class _ViewportPane extends StatelessWidget {
  const _ViewportPane({required this.controller, required this.session});

  final AiocadViewportController controller;
  final DocumentSession session;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final empty = session.boxes.isEmpty;
    return Stack(
      fit: StackFit.expand,
      children: [
        ClipRect(
          child: AiocadViewport(key: const Key('viewport'), controller: controller),
        ),
        if (empty)
          IgnorePointer(
            child: Center(
              child: Card(
                child: Padding(
                  padding: const EdgeInsets.all(16),
                  child: Text(l.emptyHint, textAlign: TextAlign.center),
                ),
              ),
            ),
          ),
        Positioned(
          right: 12,
          bottom: 12,
          child: FloatingActionButton.small(
            heroTag: null,
            tooltip: l.fitView,
            onPressed: controller.fitAll,
            child: const Icon(Icons.fit_screen),
          ),
        ),
      ],
    );
  }
}
