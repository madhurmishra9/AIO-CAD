// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart' show defaultTargetPlatform;
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../l10n/app_localizations.dart';
import '../draft/clipboard.dart';
import '../draft/constraint_ui.dart';
import '../draft/draft_controller.dart';
import '../draft/draft_menu.dart';
import '../draft/draft_view.dart';
import '../draft/rule_monitor.dart';
import '../draft/tools.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../model/workspace.dart';
import '../part/assembly_ui.dart';
import '../part/feature_ui.dart';
import '../part/measure_ui.dart';
import '../part/part_controller.dart';
import '../part/import_ui.dart';
import '../part/part_export_ui.dart';
import '../part/part_tree.dart';
import '../part/section_ui.dart';
import '../part/sketch_ui.dart';
import '../plan/preview_3d.dart';
import '../plan/library_sheet.dart';
import '../services/pictures.dart';
import '../sheet/sheet_tabs.dart';
import 'about_screen.dart';
import 'dialogs.dart';
import 'dim_style_ui.dart';
import 'dialogs.dart' as dialogs show askText;
import 'dxf_ui.dart';
import 'export_ui.dart';
import 'draft_panels.dart';
import 'gestures.dart';
import 'guide_ui.dart';
import 'keys_ui.dart';
import 'panels.dart';
import 'pdf_ui.dart';
import 'plan_dimension_dialog.dart';
import 'purge_ui.dart';
import 'rules_dialog.dart';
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

class _DocumentScreenState extends State<DocumentScreen> implements ToolHost {
  final _viewport = AiocadViewportController();
  final _commandFocus = FocusNode(debugLabel: 'command');
  final _commandText = TextEditingController();
  late final DraftController _draft = DraftController(
    host: this,
    viewport: _viewport,
    evaluate: (text, expect) => AiocadCore.instance!.evaluate(text, document: s.document, expect: expect).value,
  );
  late final RuleMonitor _rules;
  late final PartController _part;
  bool _offsetCursor = false;

  Workspace get ws => widget.workspace;
  DocumentSession get s => widget.session;

  /// Draft, Plan or a sketch: the 2D view, the command line and the drawing tools.
  bool get _drafting => s.draws2d;

  /// The tool groups of the current mode.
  List<(String, List<ToolEntry>)> _groups(AppLocalizations l) =>
      s.sheet != 0
      ? sheetToolGroups(l)
      : s.mode == WorkMode.plan
      ? planToolGroups(l)
      : s.sketch != 0
      ? sketchToolGroups(l)
      : toolGroups(l);

  @override
  DocumentSession get session => s;

  @override
  AppLocalizations get strings => AppLocalizations.of(context);

  @override
  Future<({String text, double height})?> askText(double defaultHeight) => showTextDialog(context, s, defaultHeight);

  @override
  Future<HatchFill?> askHatchFill(HatchFill current) => showHatchDialog(context, current);

  @override
  Future<List<RuleSuggestion>?> reviewRules(List<int> ids) => showRulesDialog(context, s, ids);

  @override
  Future<bool> confirmLostRules(int n) {
    final l = AppLocalizations.of(context);
    return confirm(context, title: l.lostRulesTitle, message: l.lostRulesMessage(n), action: l.lostRulesAction);
  }

  @override
  Future<void> editPlanDimension(PlanDimension dimension) => showPlanDimensionDialog(context, s, dimension);

  @override
  Future<LibraryPick?> pickLibraryItem({required bool symbols}) async {
    final library = await Library.load();
    if (!mounted) return null;
    return showLibrarySheet(context, s, library, symbols: symbols);
  }

  @override
  Future<LinkedFile?> readLink(String? path) => ws.readLink(s, path, strings);

  @override
  Future<PickedPicture?> pickPicture() async {
    final f = await widget.workspace.services.dialogs.pickPicture();
    final bytes = f == null ? null : f.bytes ?? await File(f.path!).readAsBytes();
    return bytes == null ? null : (name: p.basenameWithoutExtension(f!.name), bytes: await pngOrJpeg(bytes));
  }

  @override
  Future<String?> askName(String title, String initial) =>
      dialogs.askText(context, title: title, initial: initial, action: AppLocalizations.of(context).ok);

  @override
  double get pixelSize => _viewport.view2d.value.mmPerLogicalPixel;

  @override
  AiocadViewportController get viewport => _viewport;

  @override
  void initState() {
    super.initState();
    _viewport.document = s.document;
    _viewport.sketch = s.sketch;
    _viewport.sheet = s.sheet;
    _viewport.assembly = s.assembly;
    _showFloor();
    _shownSpace = s.space;
    _viewport.mode2d = _drafting;
    _rules = RuleMonitor(s, viewport: _viewport);
    _part = PartController(s, viewport: _viewport);
    s.addListener(_rebuild);
  }

  @override
  void didUpdateWidget(DocumentScreen old) {
    super.didUpdateWidget(old);
    if (old.session != s) {
      old.session.removeListener(_rebuild);
      _draft.escape();
      s.addListener(_rebuild);
      _viewport.sketch = 0; // the other document's
      _viewport.sheet = 0;
      _viewport.assembly = 0;
      _viewport.setFloor(0, upTo: false);
      _viewport.document = s.document;
      _viewport.sketch = s.sketch;
      _viewport.sheet = s.sheet;
      _viewport.assembly = s.assembly;
      _showFloor();
      _shownSpace = s.space;
      _viewport.mode2d = _drafting;
      _rules.session = s;
      _part.session = s;
    }
  }

  @override
  void dispose() {
    s.removeListener(_rebuild);
    _rules.dispose();
    _part.dispose();
    _draft.dispose();
    _commandFocus.dispose();
    _commandText.dispose();
    _viewport.dispose();
    super.dispose();
  }

  List<int> _shownSelection = const [];
  int _shownSpace = 0;

  void _showFloor() => _viewport.setFloor(s.floor, upTo: s.upToFloor);

  void _rebuild() {
    if (!mounted) return;
    _showFloor();
    if (_viewport.assembly != s.assembly) {
      _part.editor.done();
      _part.section.close();
      _viewport.assembly = s.assembly;
    }
    if (s.space != _shownSpace) {
      // Another sheet or floor, or a sketch started, finished or undone: what a tool had begun belongs to
      // where it was.
      _shownSpace = s.space;
      _viewport.sketch = s.sketch;
      _viewport.sheet = s.sheet;
      final selection = s.selection;
      _draft.escape();
      s.selection = selection;
      _focusCommandLine();
    }
    _viewport.mode2d = _drafting;
    // A selected constraint shows as the objects it is on.
    final sel = !_drafting
        ? const <int>[]
        : [
            for (final id in s.selection)
              if (isRule(s.document.entityType(id))) ...[
                for (final a in s.document.getAnchors(id, 'anchors')) a.id,
              ] else
                id,
          ];
    if (!_sameIds(sel, _shownSelection)) {
      _shownSelection = sel;
      _viewport.setSelection(sel);
    }
    setState(() {});
  }

  static bool _sameIds(List<int> a, List<int> b) {
    if (a.length != b.length) return false;
    for (var i = 0; i < a.length; ++i) {
      if (a[i] != b[i]) return false;
    }
    return true;
  }

  void _setMode(WorkMode m) {
    ws.services.log.add('mode ${m.name}');
    if (m != s.mode) _draft.escape();
    s.mode = m;
    _focusCommandLine();
  }

  void _startTool(DraftToolKind kind) {
    ws.services.log.add('tool ${kind.name}');
    _draft.start(kind);
    _focusCommandLine();
  }

  /// Lets the user pick the part of the drawing to print. A null window: they pressed Esc; null:
  /// they went on to something else.
  Future<({PdfBox? window})?> _pickPrintWindow() async {
    final mode = s.mode;
    if (_phone && _show3d) setState(() => _show3d = false); // the drawing, not the preview over it
    final tool = PrintWindowTool(this);
    _draft.run(tool);
    _focusCommandLine();
    final window = await tool.picked;
    if (!mounted || s.mode != mode || (_draft.tool != null && _draft.tool != tool)) return null;
    return (window: window);
  }

  Future<void> _drawSheet() async {
    final l = AppLocalizations.of(context);
    final picked = await showModalBottomSheet<DraftToolKind>(
      context: context,
      showDragHandle: true,
      isScrollControlled: true,
      constraints: BoxConstraints(maxHeight: MediaQuery.sizeOf(context).height * 0.7),
      builder: (context) => SafeArea(
        child: SingleChildScrollView(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              for (final (name, tools) in _groups(l)) ...[
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
                  child: Text(name, style: Theme.of(context).textTheme.labelMedium),
                ),
                Wrap(
                  children: [
                    for (final t in tools)
                      SizedBox(
                        width: 88,
                        child: _ToolButton(
                          key: Key('tool-${t.kind.name}'),
                          icon: toolIcon(t),
                          label: t.label,
                          tooltip: t.tip,
                          onPressed: () => Navigator.of(context).pop(t.kind),
                        ),
                      ),
                  ],
                ),
              ],
            ],
          ),
        ),
      ),
    );
    if (picked != null) _startTool(picked);
  }

  /// Desktop and tablet: the command line keeps the keyboard in Draft mode, as in other CAD
  /// programs, so typing a command or a coordinate needs no click first.
  void _focusCommandLine() {
    if (!_drafting || _phone) return;
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted && _drafting && !_CommandAction._editingText()) _commandFocus.requestFocus();
    });
  }

  bool _phone = false;

  /// Draft keys (Esc, Enter, F3/F8/F9/F10, typing) over the drawing. A focused text field
  /// keeps its keys, except Esc in the command field, which also cancels the tool.
  KeyEventResult _draftKey(FocusNode node, KeyEvent e) {
    if (!_drafting) return KeyEventResult.ignored;
    if (draftToggleKey(_draft, e) == KeyEventResult.handled) return KeyEventResult.handled;
    // Delete erases the selection when the command line is empty (it keeps focus on desktop).
    if (e is KeyDownEvent &&
        e.logicalKey == LogicalKeyboardKey.delete &&
        _draft.tool == null &&
        s.selection.isNotEmpty &&
        (!_CommandAction._editingText() || (_commandFocus.hasFocus && _commandText.text.isEmpty))) {
      _deleteSelected();
      return KeyEventResult.handled;
    }
    if (_CommandAction._editingText()) {
      if (_commandFocus.hasFocus && e is KeyDownEvent && e.logicalKey == LogicalKeyboardKey.escape) {
        _commandText.clear();
        _draft.escape();
        return KeyEventResult.handled;
      }
      return KeyEventResult.ignored;
    }
    return draftKey(_draft, e, _commandFocus, _commandText);
  }

  // ------------------------------------------------------------------ commands

  Widget _properties([VoidCallback? onEdit]) => s.assembly != 0
      ? AssemblyProperties(session: s, part: _part, onEdit: onEdit)
      : PropertiesPanel(session: s, part: _part);

  void _addBox() {
    final l = AppLocalizations.of(context);
    _part.editor.done();
    try {
      s.addBox(l.opAddBox);
    } on Object catch (e) {
      showError(context, e);
    }
  }

  /// A sketch on a face for the points of holes.
  void _startHoles(ShapeRef face) {
    final l = AppLocalizations.of(context);
    s.addSketch(l.opAddSketch, face: face);
    _startTool(DraftToolKind.point);
    ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(l.holePointsHint)));
  }

  void _startSketch() {
    _part.editor.done();
    unawaited(startSketch(context, s, _part));
  }

  /// The step that failed, with what is wrong and its sizes.
  void _showProblem(int step) {
    s.selected = step;
    if (_phone) _showSheet((_) => _properties());
  }

  /// Phones: the properties, over the view.
  void _showProperties() => _showSheet(
    (context) => _drafting
        ? DraftPropertiesPanel(
            session: s,
            part: _part,
            onTool: (kind) {
              Navigator.of(context).pop(); // the drawing is behind it
              _startTool(kind);
            },
          )
        : _properties(() => Navigator.of(context).pop()),
  );

  void _escapePart() => _part.editor.active
      ? _part.editor.cancel()
      : _part.assembly.active
      ? _part.assembly.cancel()
      : _part.clear();

  void _addPart() {
    _part.assembly.done();
    unawaited(addParts(context, ws, s));
  }

  /// Copies the selected objects for [_paste], in this drawing or another; [cut] erases them as well.
  void _copy({bool cut = false}) {
    if (!_drafting) return;
    final l = AppLocalizations.of(context);
    final sel = [
      for (final id in s.selection)
        if (!isRule(s.document.entityType(id))) id,
    ];
    if (sel.isEmpty) return _draft.say(l.clipSelect);
    try {
      final copied = s.document.copy(sel);
      ws.clipboard = copied.clip;
      if (cut) s.erase(l.clipCut, copied.objects);
      _draft.say(
        copied.left > 0
            ? l.clipLeft(copied.left)
            : cut
            ? l.clipCutDone(copied.objects.length)
            : l.clipCopied(copied.objects.length),
      );
    } on Object catch (e) {
      showError(context, e);
    }
  }

  void _paste() {
    final clip = ws.clipboard;
    if (!_drafting || clip == null) return;
    ws.services.log.add('tool paste');
    _draft.run(PasteTool(this, clip));
    _focusCommandLine();
  }

  void _deleteSelected() {
    if (_drafting) {
      final sel = s.selection;
      if (sel.isEmpty) return;
      try {
        s.erase(AppLocalizations.of(context).toolErase, sel);
      } on Object catch (e) {
        showError(context, e);
      }
      return;
    }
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

  Future<void> _importModel() async {
    final before = s.document.revision;
    await importModel(context, ws, s);
    if (mounted && !s.document.isDisposed && s.document.revision != before) _viewport.fitAll();
  }

  Future<void> _exportAs() async {
    final shows3d = _viewport.isReady && (!s.mode.is2d || _preview);
    final format = await pickExportFormat(context, s, shows3d: shows3d);
    if (format == null || !mounted) return;
    if (!s.mode.is2d) _part.editor.done();
    // The drawing, if that is what shows; else the sheets.
    Future<void> page(PageFormat f) => s.mode.is2d && s.sheet == 0
        ? exportPage(context, ws, s, _viewport, f, pickWindow: _pickPrintWindow)
        : exportSheets(context, ws, s, f);
    switch (format) {
      case ExportFormat.pdf:
        await page(PageFormat.pdf);
      case ExportFormat.svg:
        await page(PageFormat.svg);
      case ExportFormat.png:
        await page(PageFormat.png);
      case ExportFormat.picture:
        await exportPicture(context, ws, s, _viewport);
      case ExportFormat.dxf:
        await exportDxf(context, ws, s);
      case ExportFormat.dwg:
        await exportDwg(context, ws, s);
      case ExportFormat.step:
        await exportSolids(context, ws, s, SolidFormat.step);
      case ExportFormat.iges:
        await exportSolids(context, ws, s, SolidFormat.iges);
      case ExportFormat.stl:
        await exportSolids(context, ws, s, SolidFormat.stl);
      case ExportFormat.gltf:
        await exportSolids(context, ws, s, SolidFormat.gltf);
      case ExportFormat.obj:
        await exportSolids(context, ws, s, SolidFormat.obj);
    }
  }

  /// Straight to the PDF of what shows.
  Future<void> _print() async {
    if (!s.mode.is2d) _part.editor.done();
    await (s.mode.is2d && s.sheet == 0
        ? exportPage(context, ws, s, _viewport, PageFormat.pdf, pickWindow: _pickPrintWindow)
        : exportSheets(context, ws, s, PageFormat.pdf));
  }

  void _showKeys() =>
      unawaited(Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const KeysScreen())));

  Future<void> _closeOthers(DocumentSession keep) async {
    for (final o in List.of(ws.sessions)) {
      if (o != keep && (!mounted || !await closeSession(context, ws, o))) return;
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
      key(LogicalKeyboardKey.keyE): _Command(() => unawaited(_exportAs())),
      key(LogicalKeyboardKey.keyP): _Command(() => unawaited(_print())),
      key(LogicalKeyboardKey.digit1): _Command(() => _setMode(WorkMode.part)),
      key(LogicalKeyboardKey.digit2): _Command(() => _setMode(WorkMode.draft)),
      key(LogicalKeyboardKey.digit3): _Command(() => _setMode(WorkMode.plan)),
      key(LogicalKeyboardKey.digit0): _Command(_viewport.fitAll),
      const SingleActivator(LogicalKeyboardKey.f1): _Command(_showKeys),
      if (_drafting) key(LogicalKeyboardKey.keyA): _Command(_draft.selectAll, yieldsToText: true),
      if (_drafting) ...{
        key(LogicalKeyboardKey.keyC): _Command(_copy, yieldsToText: true),
        key(LogicalKeyboardKey.keyX): _Command(() => _copy(cut: true), yieldsToText: true),
        // With nothing copied here, it pastes text into the command line.
        if (ws.clipboard != null) key(LogicalKeyboardKey.keyV): _Command(_paste, yieldsToText: true),
      },
      key(LogicalKeyboardKey.keyZ): _Command(s.undo, yieldsToText: true),
      key(LogicalKeyboardKey.keyZ, shift: true): _Command(s.redo, yieldsToText: true),
      if (!_apple) key(LogicalKeyboardKey.keyY): _Command(s.redo, yieldsToText: true),
      key(LogicalKeyboardKey.keyS): _Command(() => unawaited(_save())),
      key(LogicalKeyboardKey.keyS, shift: true): _Command(() => unawaited(_save(saveAs: true))),
      key(LogicalKeyboardKey.keyO): _Command(() => unawaited(openDocument(context, ws))),
      key(LogicalKeyboardKey.keyN): _Command(_newDocument),
      key(LogicalKeyboardKey.keyW): _Command(() => unawaited(_close())),
      if (_drafting) ...{
        key(LogicalKeyboardKey.keyG): _Command(() => s.canGroup ? s.group(AppLocalizations.of(context).opGroup) : null),
        key(LogicalKeyboardKey.keyG, shift: true): _Command(
          () => s.groupsOf(s.selection).isEmpty ? null : s.ungroup(AppLocalizations.of(context).opUngroup),
        ),
      },
      const SingleActivator(LogicalKeyboardKey.delete): _Command(_deleteSelected, yieldsToText: true),
      const SingleActivator(LogicalKeyboardKey.backspace): _Command(_deleteSelected, yieldsToText: true),
      if (!_drafting) const SingleActivator(LogicalKeyboardKey.escape): _Command(_escapePart, yieldsToText: true),
    };
  }

  /// Plan mode's 3D preview is open (beside the drawing, or in its place on phones).
  bool _show3d = false;
  bool get _preview => _show3d && s.plans;

  Widget _draftColumn(bool phone) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      if (s.sketch != 0) SketchBar(key: const Key('sketchBar'), session: s, part: _part),
      Expanded(
        child: _DraftPane(
          draft: _draft,
          rules: _rules,
          controller: _viewport,
          session: s,
          offsetCursor: _offsetCursor,
          onPointerDown: _focusCommandLine,
          onMenu: (at, global) => unawaited(
            showDraftMenu(
              context,
              _draft,
              at,
              global,
              onTool: _startTool,
              onDelete: _deleteSelected,
              onCopy: _copy,
              onCut: () => _copy(cut: true),
              onPaste: ws.clipboard == null ? null : _paste,
              onProperties: _phone ? _showProperties : null,
            ),
          ),
        ),
      ),
      CommandBar(
        key: const Key('commandBar'),
        draft: _draft,
        units: s.units,
        focus: _commandFocus,
        text: _commandText,
        compact: phone,
      ),
    ],
  );

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return LayoutBuilder(
      builder: (context, constraints) {
        final width = constraints.maxWidth;
        final phone = width < _tablet;
        _phone = phone;
        final panelWidth = width >= _desktop ? 340.0 : 300.0;
        final mobileStorage = ws.services.dialogs.savesInAppStorage;

        final body = Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (!phone)
              _DocumentTabs(
                workspace: ws,
                onNew: _newDocument,
                onClose: (o) => unawaited(closeSession(context, ws, o)),
                onCloseOthers: _closeOthers,
              ),
            if (phone)
              Padding(
                padding: const EdgeInsets.fromLTRB(8, 4, 8, 4),
                child: Center(
                  child: ModeSwitcher(mode: s.mode, onChanged: _setMode),
                ),
              ),
            if (s.importReport != null) DxfImportBanner(session: s),
            Expanded(
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  if (!phone)
                    _drafting
                        ? _DraftRail(draft: _draft, groups: _groups(l), onTool: _startTool)
                        : _ToolRail(
                            assembly: s.assembly != 0,
                            onSketch: _startSketch,
                            onBox: _addBox,
                            onAddPart: _addPart,
                            onMate: () => startMate(context, _part),
                          ),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Expanded(
                          child: ThreeFingerUndo(
                          onUndo: s.document.canUndo ? s.undo : null,
                          onRedo: s.document.canRedo ? s.redo : null,
                          child: !_drafting
                              ? LayoutBuilder(
                                  builder: (context, space) => Column(
                                    crossAxisAlignment: CrossAxisAlignment.stretch,
                                    children: [
                                      Expanded(
                                        child: _PartPane(controller: _viewport, session: s, part: _part, onProblem: _showProblem, onHolePoints: _startHoles),
                                      ),
                                      // A keyboard may leave little: some of it stays for the part.
                                      FeatureBar(part: _part, maxHeight: space.maxHeight * 0.65),
                                      MateBar(part: _part),
                                    ],
                                  ),
                                )
                              : _preview && phone
                              ? PlanPreview(
                                  key: const Key('planPreview'),
                                  session: s,
                                  onClose: () => setState(() => _show3d = false),
                                )
                              : _preview
                              ? Row(
                                  crossAxisAlignment: CrossAxisAlignment.stretch,
                                  children: [
                                    Expanded(child: _draftColumn(phone)),
                                    const VerticalDivider(width: 1),
                                    Expanded(
                                      child: PlanPreview(key: const Key('planPreview'), session: s),
                                    ),
                                  ],
                                )
                              : _draftColumn(phone),
                          ),
                        ),
                        SheetTabs(session: s, phone: phone),
                      ],
                    ),
                  ),
                  if (!phone)
                    SizedBox(
                      width: panelWidth,
                      child: Material(
                        elevation: 1,
                        child: SidePanels(
                          session: s,
                          workspace: ws,
                          drafting: _drafting,
                          planning: s.plans,
                          part: _part,
                          onTool: _startTool,
                        ),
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
            actions: {_Command: _CommandAction(() => _commandFocus.hasFocus && _commandText.text.isEmpty)},
            child: Focus(
              onKeyEvent: _draftKey,
              skipTraversal: true,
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
                      if (!phone)
                        Padding(
                          padding: const EdgeInsets.symmetric(horizontal: 8),
                          child: ModeSwitcher(mode: s.mode, onChanged: _setMode),
                        ),
                      if (s.plans)
                        IconButton(
                          key: const Key('toggle3d'),
                          tooltip: _show3d ? l.previewHide : l.previewShow,
                          isSelected: _show3d,
                          icon: const Icon(Icons.view_in_ar_outlined),
                          selectedIcon: const Icon(Icons.view_in_ar),
                          onPressed: () => setState(() => _show3d = !_show3d),
                        ),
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
                            case 'exportAs':
                              unawaited(_exportAs());
                            case 'importModel':
                              _part.editor.done();
                              unawaited(s.assembly == 0 ? _importModel() : addPartsFromFile(context, ws, s));
                            case 'exportDrawing':
                              ws.exportAsDrawing(s, l.drawingTitle(s.title));
                            case 'newAssembly':
                              _part.editor.done();
                              unawaited(newAssembly(context, s));
                            case 'newSheet':
                              unawaited(newSheet(context, s));
                            case 'documents':
                              unawaited(_switchDocument());
                            case 'units':
                              unawaited(_units());
                            case 'dimstyle':
                              unawaited(dimensionStyleDialog(context, s));
                            case 'purge':
                              unawaited(purgeDialog(context, s));
                            case 'fit':
                              _viewport.fitAll();
                            case 'close':
                              unawaited(_close());
                            case 'guide':
                              unawaited(
                                Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const GuideScreen())),
                              );
                            case 'keys':
                              _showKeys();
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
                          if (!s.mode.is2d)
                            PopupMenuItem(
                              key: const Key('menu-import-model'),
                              value: 'importModel',
                              child: Text(l.importModel),
                            ),
                          PopupMenuItem(value: 'saveAs', child: Text(l.saveAs)),
                          if (mobileStorage) PopupMenuItem(value: 'export', child: Text(l.exportCopy)),
                          PopupMenuItem(key: const Key('menu-export'), value: 'exportAs', child: Text(l.exportMenu)),
                          if (s.plans)
                            PopupMenuItem(
                              key: const Key('menu-export-drawing'),
                              value: 'exportDrawing',
                              child: Text(l.exportDrawing),
                            ),
                          if (phone && ws.sessions.length > 1)
                            PopupMenuItem(value: 'documents', child: Text(l.switchDocument)),
                          if (s.mode == WorkMode.part)
                            PopupMenuItem(key: const Key('menu-new-assembly'), value: 'newAssembly', child: Text(l.newAssemblyMenu)),
                          PopupMenuItem(key: const Key('menu-new-sheet'), value: 'newSheet', child: Text(l.newSheetMenu)),
                          PopupMenuItem(
                            key: const Key('menu-units'),
                            value: 'units',
                            child: Text(l.unitsMenu(s.units)),
                          ),
                          if (_drafting)
                            PopupMenuItem(
                              key: const Key('menu-dimstyle'),
                              value: 'dimstyle',
                              child: Text(l.dimStyleMenu),
                            ),
                          if (_drafting) PopupMenuItem(key: const Key('menu-purge'), value: 'purge', child: Text(l.purgeMenu)),
                          PopupMenuItem(value: 'fit', child: Text(l.fitView)),
                          PopupMenuItem(key: const Key('menu-close'), value: 'close', child: Text(l.closeDocument)),
                          PopupMenuItem(key: const Key('menu-guide'), value: 'guide', child: Text(l.guide)),
                          PopupMenuItem(key: const Key('menu-keys'), value: 'keys', child: Text(l.keysTitle)),
                          PopupMenuItem(key: const Key('menu-about'), value: 'about', child: Text(l.about)),
                        ],
                      ),
                    ],
                  ),
                  body: body,
                  bottomNavigationBar: phone
                      ? _PhoneBar(
                          drafting: _drafting,
                          onDraw: () => unawaited(_drawSheet()),
                          offsetCursor: _offsetCursor,
                          onOffsetCursor: () => setState(() => _offsetCursor = !_offsetCursor),
                          assembly: s.assembly != 0,
                          onSketch: _startSketch,
                          onBox: _addBox,
                          onAddPart: _addPart,
                          onMate: () => startMate(context, _part),
                          onObjects: () =>
                              _showSheet((context) => _drafting
                                  ? DraftObjectsPanel(session: s, onPicked: () => Navigator.of(context).pop())
                                  : s.assembly != 0
                                  ? AssemblyTree(session: s, part: _part, workspace: ws, onEdit: () => Navigator.of(context).pop())
                                  : PartTree(session: s, part: _part, workspace: ws, onEdit: () => Navigator.of(context).pop())),
                          onProperties: _showProperties,
                          onLayers: () => _showSheet(
                            (_) => LayersAndVariables(session: s, planning: s.plans),
                          ),
                        )
                      : null,
                ),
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
  _CommandAction(this.idle);

  /// The field with focus is the command line, with nothing typed: it needs no keys of its own.
  final bool Function() idle;

  @override
  bool isEnabled(_Command intent) => !(intent.yieldsToText && _editingText() && !idle());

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

/// Part / Draft / Plan.
class ModeSwitcher extends StatelessWidget {
  const ModeSwitcher({super.key, required this.mode, required this.onChanged});

  final WorkMode mode;
  final ValueChanged<WorkMode> onChanged;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return SegmentedButton<String>(
      key: const Key('modes'),
      showSelectedIcon: false,
      segments: [
        ButtonSegment(value: 'part', icon: const Icon(Icons.view_in_ar_outlined), label: Text(l.modePart)),
        ButtonSegment(value: 'draft', icon: const Icon(Icons.architecture), label: Text(l.modeDraft)),
        ButtonSegment(value: 'plan', icon: const Icon(Icons.home_work_outlined), label: Text(l.modePlan)),
      ],
      selected: {mode.name},
      onSelectionChanged: (v) => onChanged(WorkMode.values.byName(v.first)),
    );
  }
}

class _DocumentTabs extends StatelessWidget {
  const _DocumentTabs({required this.workspace, required this.onNew, required this.onClose, required this.onCloseOthers});

  final Workspace workspace;
  final VoidCallback onNew;
  final void Function(DocumentSession) onClose, onCloseOthers;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    return Material(
      color: scheme.surfaceContainer,
      child: SizedBox(
        height: tapSize(context) + 2, // the line below the one that shows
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
                        onSecondaryTapUp: (d) => unawaited(
                          showMenuAt(context, d.globalPosition, [
                            [
                              (key: 'close', icon: Icons.close, text: l.closeWhat(o.title), keys: null, run: () => onClose(o)),
                              if (workspace.sessions.length > 1)
                                (key: 'closeOthers', icon: null, text: l.closeOthers, keys: null, run: () => onCloseOthers(o)),
                            ],
                          ]),
                        ),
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
  const _ToolRail({
    required this.assembly,
    required this.onSketch,
    required this.onBox,
    required this.onAddPart,
    required this.onMate,
  });

  /// An assembly shows, which is made of parts and mates.
  final bool assembly;
  final VoidCallback onAddPart, onMate;

  final VoidCallback onSketch;
  final VoidCallback onBox;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return Material(
      color: Theme.of(context).colorScheme.surfaceContainerLow,
      child: SizedBox(
        width: 72,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            const SizedBox(height: 8),
            if (assembly)
              ..._assemblyTools(l, onAddPart, onMate)
            else ...[
              _ToolButton(
                key: const Key('newSketch'),
                icon: const Icon(Icons.draw_outlined),
                label: l.toolSketch,
                tooltip: l.toolSketchTip,
                onPressed: onSketch,
              ),
              _ToolButton(
                key: const Key('addBox'),
                icon: const Icon(Icons.check_box_outline_blank),
                label: l.toolBox,
                tooltip: l.toolBoxTip,
                onPressed: onBox,
              ),
            ],
          ],
        ),
      ),
    );
  }
}

List<Widget> _assemblyTools(AppLocalizations l, VoidCallback onAddPart, VoidCallback onMate) => [
  _ToolButton(
    key: const Key('addPart'),
    icon: const Icon(Icons.add_box_outlined),
    label: l.addPart,
    tooltip: l.addPartTip,
    onPressed: onAddPart,
  ),
  _ToolButton(
    key: const Key('addMate'),
    icon: const Icon(Icons.link),
    label: l.mate,
    tooltip: l.mateTip,
    onPressed: onMate,
  ),
];

class _ToolButton extends StatelessWidget {
  const _ToolButton({
    super.key,
    required this.icon,
    required this.label,
    required this.tooltip,
    required this.onPressed,
  });

  final Widget icon;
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
              icon,
              const SizedBox(height: 4),
              // Whole words, smaller where there is no room for large ones.
              FittedBox(
                fit: BoxFit.scaleDown,
                child: Text(label, style: Theme.of(context).textTheme.labelSmall, maxLines: 1),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _PhoneBar extends StatelessWidget {
  const _PhoneBar({
    required this.drafting,
    required this.onDraw,
    required this.offsetCursor,
    required this.onOffsetCursor,
    required this.assembly,
    required this.onSketch,
    required this.onBox,
    required this.onAddPart,
    required this.onMate,
    required this.onObjects,
    required this.onProperties,
    required this.onLayers,
  });

  final bool drafting;
  final VoidCallback onDraw;
  final bool offsetCursor;
  final VoidCallback onOffsetCursor;
  final bool assembly;
  final VoidCallback onAddPart, onMate;
  final VoidCallback onSketch;
  final VoidCallback onBox;
  final VoidCallback onObjects;
  final VoidCallback onProperties;
  final VoidCallback onLayers;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return BottomAppBar(
      height: 56 + MediaQuery.textScalerOf(context).scale(16),
      padding: const EdgeInsets.symmetric(horizontal: 8),
      child: Row(
        mainAxisAlignment: MainAxisAlignment.spaceAround,
        children: [
          for (final b in <Widget>[
            if (drafting) ...[
              _ToolButton(
                key: const Key('drawSheet'),
                icon: const Icon(Icons.draw_outlined),
                label: l.groupDraw,
                tooltip: l.groupDraw,
                onPressed: onDraw,
              ),
              _ToolButton(
                key: const Key('offsetCursor'),
                icon: Icon(offsetCursor ? Icons.ads_click : Icons.touch_app_outlined),
                label: l.toolCursor,
                tooltip: l.offsetCursor,
                onPressed: onOffsetCursor,
              ),
            ] else if (assembly)
              ..._assemblyTools(l, onAddPart, onMate)
            else ...[
              _ToolButton(
                key: const Key('newSketch'),
                icon: const Icon(Icons.draw_outlined),
                label: l.toolSketch,
                tooltip: l.toolSketchTip,
                onPressed: onSketch,
              ),
              _ToolButton(
                key: const Key('addBox'),
                icon: const Icon(Icons.check_box_outline_blank),
                label: l.toolBox,
                tooltip: l.toolBoxTip,
                onPressed: onBox,
              ),
            ],
            _ToolButton(
              key: const Key('objectsSheet'),
              icon: const Icon(Icons.list),
              label: l.objects,
              tooltip: l.objects,
              onPressed: onObjects,
            ),
            _ToolButton(
              key: const Key('propertiesSheet'),
              icon: const Icon(Icons.tune),
              label: l.properties,
              tooltip: l.properties,
              onPressed: onProperties,
            ),
            _ToolButton(
              key: const Key('layersSheet'),
              icon: const Icon(Icons.layers_outlined),
              label: l.layers,
              tooltip: l.layers,
              onPressed: onLayers,
            ),
          ])
            Expanded(child: b),
        ],
      ),
    );
  }
}

/// The 3D view of Part mode: tap to select, and a bar while the part is being rebuilt.
class _PartPane extends StatelessWidget {
  const _PartPane({required this.controller, required this.session, required this.part, required this.onProblem, required this.onHolePoints});

  final AiocadViewportController controller;
  final DocumentSession session;
  final PartController part;
  final ValueChanged<int> onProblem;
  final ValueChanged<ShapeRef> onHolePoints;

  /// The directions of the view menu: yaw and pitch.
  static const _views = {
    'top': (-90.0, 90.0),
    'front': (-90.0, 0.0),
    'right': (0.0, 0.0),
    'left': (180.0, 0.0),
    'back': (90.0, 0.0),
    'bottom': (-90.0, -90.0),
    'corner': (-60.0, 30.0),
  };

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    String name(String view) => switch (view) {
      'top' => l.viewTop,
      'front' => l.viewFront,
      'right' => l.viewRight,
      'left' => l.viewLeft,
      'back' => l.viewBack,
      'bottom' => l.viewBottom,
      _ => l.viewCorner,
    };
    return Stack(
      fit: StackFit.expand,
      children: [
        ClipRect(
          child: MouseRegion(
            onHover: (e) {
              // A mouse, or a pen held just above the screen.
              if (e.kind != PointerDeviceKind.touch) part.hoverAt(e.localPosition);
            },
            onExit: (_) => part.hoverAt(null),
            child: GestureDetector(
              onTapUp: (d) {
                final keys = HardwareKeyboard.instance;
                part.pickAt(
                  d.localPosition,
                  add: part.several || keys.isControlPressed || keys.isMetaPressed || keys.isShiftPressed,
                  // Fingers are less exact than a mouse.
                  radius: d.kind == PointerDeviceKind.mouse ? 6 : 14,
                );
              },
              onLongPressStart: (d) => unawaited(selectFromList(context, part, d.localPosition, d.globalPosition, 14)),
              onSecondaryTapUp: (d) => unawaited(selectFromList(context, part, d.localPosition, d.globalPosition, 6)),
              child: AiocadViewport(
                key: const Key('viewport'),
                controller: controller,
                onGrab: part.assembly.beginDrag,
                onDrag: part.assembly.dragTo,
                onDrop: ({required kept}) => kept ? part.assembly.drop(l.opMovePart) : part.assembly.dropped(),
              ),
            ),
          ),
        ),
        MeasureLine(part: part),
        if (session.assembly != 0 ? session.document.listIn('instance', session.assembly).isEmpty : !session.hasPart)
          IgnorePointer(
            child: Center(
              child: Card(
                child: Padding(
                  padding: const EdgeInsets.all(16),
                  child: Text(session.assembly != 0 ? l.assemblyEmpty : l.emptyHint, textAlign: TextAlign.center),
                ),
              ),
            ),
          ),
        ListenableBuilder(
          listenable: part,
          builder: (context, _) => !part.busy
              ? const SizedBox()
              : Align(
                  alignment: Alignment.topCenter,
                  child: LinearProgressIndicator(
                    key: const Key('partProgress'),
                    semanticsLabel: l.partRebuilding,
                    value: part.progress > 0 ? part.progress : null,
                  ),
                ),
        ),
        SectionHandle(part: part),
        FeatureHandle(part: part),
        Positioned(left: 12, right: 12, top: 12, child: PartNotices(part: part, onStep: onProblem)),
        Positioned(
          left: 12,
          right: 72,
          bottom: 12,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            mainAxisSize: MainAxisSize.min,
            children: [
              SectionBar(part: part),
              MeasureReadout(part: part),
              if (session.assembly != 0) AssemblyOffers(part: part) else FeatureOffers(part: part, onHolePoints: onHolePoints),
            ],
          ),
        ),
        Positioned(
          right: 12,
          top: 12,
          bottom: 12,
          // From the corner up, and in a second column where the view is too short for one.
          child: Wrap(
            direction: Axis.vertical,
            verticalDirection: VerticalDirection.up,
            textDirection: TextDirection.rtl,
            crossAxisAlignment: WrapCrossAlignment.center,
            spacing: 8,
            runSpacing: 8,
            children: [
              FloatingActionButton.small(
                heroTag: null,
                tooltip: l.fitView,
                onPressed: controller.fitAll,
                child: const Icon(Icons.fit_screen),
              ),
              PopupMenuButton<String>(
                key: const Key('viewFrom'),
                tooltip: l.viewFrom,
                icon: const Icon(Icons.threed_rotation),
                onSelected: (v) => controller.lookFrom(_views[v]!.$1, _views[v]!.$2),
                itemBuilder: (context) => [
                  for (final v in _views.keys)
                    PopupMenuItem(key: Key('view-$v'), value: v, child: Text(name(v))),
                ],
              ),
              if (session.bodies.isNotEmpty || session.meshes.isNotEmpty) ...[
                SectionButton(part: part),
                ListenableBuilder(
                  listenable: part,
                  builder: (context, _) => IconButton(
                    key: const Key('selectSeveral'),
                    tooltip: l.selectSeveral,
                    isSelected: part.several,
                    style: IconButton.styleFrom(
                      backgroundColor: part.several ? Theme.of(context).colorScheme.secondaryContainer : null,
                    ),
                    icon: const Icon(Icons.library_add_check_outlined),
                    onPressed: () => part.several = !part.several,
                  ),
                ),
              ],
            ],
          ),
        ),
      ],
    );
  }
}

class _DraftRail extends StatelessWidget {
  const _DraftRail({required this.draft, required this.groups, required this.onTool});

  final DraftController draft;
  final List<(String, List<ToolEntry>)> groups;
  final ValueChanged<DraftToolKind> onTool;

  /// Height of the labelled single column: tools at 62 px plus the group headings.
  static double _columnHeight(int tools, int groups) => tools * 64.0 + groups * 36;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final text = Theme.of(context).textTheme.labelSmall;
    final count = groups.fold(0, (n, g) => n + g.$2.length);
    return LayoutBuilder(
      builder: (context, constraints) {
        // Too short for one labelled column: two columns of icons, names in tooltips.
        final twoColumns = constraints.maxHeight < _columnHeight(count, groups.length);
        return Material(
          color: scheme.surfaceContainerLow,
          child: SizedBox(
            width: twoColumns ? 104 : 72,
            child: ListenableBuilder(
              listenable: draft,
              builder: (context, _) {
                BoxDecoration? active(ToolEntry t) => draft.tool?.kind == t.kind
                    ? BoxDecoration(color: scheme.secondaryContainer, borderRadius: BorderRadius.circular(12))
                    : null;
                return ListView(
                  children: [
                    for (final (name, tools) in groups) ...[
                      Padding(
                        padding: EdgeInsets.only(top: twoColumns ? 6 : 10, bottom: twoColumns ? 2 : 4),
                        child: Text(name, textAlign: TextAlign.center, style: text),
                      ),
                      if (twoColumns)
                        Wrap(
                          alignment: WrapAlignment.center,
                          children: [
                            for (final t in tools)
                              Container(
                                decoration: active(t),
                                margin: const EdgeInsets.all(1),
                                child: IconButton(
                                  key: Key('tool-${t.kind.name}'),
                                  tooltip: t.tip,
                                  icon: toolIcon(t),
                                  onPressed: () => onTool(t.kind),
                                ),
                              ),
                          ],
                        )
                      else
                        for (final t in tools)
                          Container(
                            decoration: active(t),
                            margin: const EdgeInsets.symmetric(horizontal: 4, vertical: 1),
                            child: _ToolButton(
                              key: Key('tool-${t.kind.name}'),
                              icon: toolIcon(t),
                              label: t.label,
                              tooltip: t.tip,
                              onPressed: () => onTool(t.kind),
                            ),
                          ),
                    ],
                  ],
                );
              },
            ),
          ),
        );
      },
    );
  }
}

class _DraftPane extends StatelessWidget {
  const _DraftPane({
    required this.draft,
    required this.rules,
    required this.controller,
    required this.session,
    required this.offsetCursor,
    required this.onPointerDown,
    required this.onMenu,
  });

  final VoidCallback onPointerDown;
  final void Function(Offset at, Offset global) onMenu;
  final DraftController draft;
  final RuleMonitor rules;
  final AiocadViewportController controller;
  final DocumentSession session;
  final bool offsetCursor;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final plan = session.plans, sheet = session.sheet != 0;
    final empty = sheet
        ? session.here('view').isEmpty
        : [...draftTypes, ...planTypes].every((t) => session.here(t).isEmpty);
    return Stack(
      fit: StackFit.expand,
      children: [
        ClipRect(
          child: DraftViewport(
            draft: draft,
            viewport: controller,
            offsetCursor: offsetCursor,
            onPointerDown: onPointerDown,
            onMenu: onMenu,
          ),
        ),
        // Over the drawing, so that a tap on a glyph isn't also a click in it.
        ClipRect(
          child: ConstraintGlyphs(
            draft: draft,
            monitor: rules,
            viewport: controller,
            session: session,
            typeName: (t) => typeLabel(l, t),
          ),
        ),
        Positioned(
          left: 12,
          bottom: 12,
          child: ConstraintStateChip(monitor: rules, draft: draft),
        ),
        if (empty)
          IgnorePointer(
            child: ListenableBuilder(
              listenable: draft,
              builder: (context, _) => draft.tool != null
                  ? const SizedBox.shrink()
                  : Align(
                      alignment: const Alignment(0, -0.6),
                      child: Card(
                        child: Padding(
                          padding: const EdgeInsets.all(16),
                          child: Text(
                            sheet
                                ? l.sheetEmptyHint
                                : plan
                                ? l.planEmptyHint
                                : session.sketch != 0
                                ? l.sketchEmptyHint
                                : l.draftEmptyHint,
                            textAlign: TextAlign.center),
                        ),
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
