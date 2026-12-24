// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';

import '../services/file_dialogs.dart';
import '../services/recovery_store.dart';
import 'units.dart';

/// What to import of a 3D file.
class ModelChoice {
  const ModelChoice({this.parts, this.scale = 1, this.centre = false});

  /// Which of [ModelFile.parts]; null: all that can be used.
  final List<int>? parts;
  final double scale;
  final bool centre;
}

/// Part (3D bodies), Draft (2D drawing) and Plan (walls, openings and rooms, drawn in 2D).
enum WorkMode { part, draft, plan }

/// Draft and Plan both work in the 2D view, with the same tools for drawing and editing.
extension WorkModeView on WorkMode {
  bool get is2d => this != WorkMode.part;
}

/// Entity types drawn in Draft mode.
const draftTypes = [
  'line', 'circle', 'arc', 'ellipse', 'spline', 'polyline', 'point', 'text', 'dimension', 'hatch', 'insert', //
];

/// Plan mode objects (ADR-019, ADR-023).
const planTypes = [
  'wall', 'opening', 'room', 'column', 'stair', 'slab', 'beam', 'roof', 'plot', 'north_arrow', //
];

/// Where drawing tools draw: in the drawing or plan, on a sketch, or on a sheet.
enum DrawnOn { drawing, sketch, sheet }

/// One open document: the engine document plus what the UI tracks about it (file, title,
/// selection, autosave state). Every edit method is one undoable transaction.
class DocumentSession extends ChangeNotifier {
  DocumentSession({
    required this.document,
    required this.title,
    this.path,
    String? recoveryKey,
    this.importReport,
    this.importFormat = 'DXF',
  }) : recoveryKey = recoveryKey ?? RecoveryStore.newKey() {
    _changes = document.changes.listen((_) => _changed());
  }

  final AiocadDocument document;

  /// Recovery files for this session are written under this key.
  final String recoveryKey;

  String title;

  /// Where the document lives, or null if it was never saved.
  String? path;

  /// What importing the file this session came from did, while the user hasn't dismissed it.
  DxfReport? importReport;

  /// The format of the file this session was imported from: "DXF" or "DWG".
  final String importFormat;

  /// Building its solids ended the app the last time, so it was opened with nothing built.
  bool unfinishedBuild = false;

  void dismissImportReport() {
    importReport = null;
    _changed();
  }

  /// Revision written by the last autosave (to skip unchanged documents).
  int autosavedRevision = -1;

  late final StreamSubscription<int> _changes;
  List<int> _selection = const [];
  WorkMode? _mode;

  /// Until changed: Part for documents with steps or bodies, else Plan with plan objects, else
  /// Draft with drawing entities, else Part.
  WorkMode get mode => _mode ??= hasPart
      ? WorkMode.part
      : planTypes.any((t) => document.list(t).isNotEmpty) || document.list('level').isNotEmpty
      ? WorkMode.plan
      : draftTypes.any((t) => document.list(t).isNotEmpty)
      ? WorkMode.draft
      : WorkMode.part;
  set mode(WorkMode m) {
    final elsewhere = _sketch != 0 || _sheet != 0 || _assembly != 0;
    if (m == _mode && !elsewhere) return;
    // Solids and their steps are on no drawing, and a drawing's objects on no solid.
    if (elsewhere || m.is2d != mode.is2d) _selection = const [];
    _mode = m;
    _sketch = _sheet = _assembly = 0;
    _changed();
  }

  int _sketch = 0;

  /// The sketch being drawn on, or 0. While there is one, Part mode works as Draft does, on the
  /// sketch's plane. Undoing what made the sketch leaves it.
  int get sketch => _sketch;
  set sketch(int id) {
    if (id == _sketch) return;
    _sketch = id;
    _sheet = _assembly = 0;
    _selection = const [];
    _changed();
  }

  int _sheet = 0;

  /// The sheet that shows (ADR-022), or 0 for the drawing, plan or part itself.
  int get sheet => _sheet;
  set sheet(int id) {
    if (id == _sheet) return;
    _sheet = id;
    _sketch = _assembly = 0;
    _selection = const [];
    _changed();
  }

  int _assembly = 0;

  /// The assembly that shows (ADR-024) instead of the bodies, or 0. It is part of Part mode.
  int get assembly => _assembly;
  set assembly(int id) {
    if (id == _assembly) return;
    _assembly = id;
    _sketch = _sheet = 0;
    if (id != 0) _mode = WorkMode.part;
    _selection = const [];
    _changed();
  }

  int _floor = 0;

  /// The floor that Draft and Plan draw on (ADR-023): a level, or 0 for the ground floor, which is the
  /// drawing itself. It stays while a sheet shows.
  int get floor => _floor;
  set floor(int id) {
    if (id == _floor) return;
    _floor = id;
    if (space == id) _selection = const [];
    _changed();
  }

  bool _upToFloor = false;

  /// 3D leaves out the floors above [floor].
  bool get upToFloor => _upToFloor;
  set upToFloor(bool on) {
    if (on == _upToFloor) return;
    _upToFloor = on;
    _changed();
  }

  /// The plan's 3D view: the colours of the layers instead of the materials'.
  bool planByLayer = false;

  /// The sketch, sheet or level that is drawn on, or 0: what is drawn has it as its owner.
  int get space => _sketch != 0
      ? _sketch
      : _sheet != 0
      ? _sheet
      : mode.is2d
      ? _floor
      : 0;

  DrawnOn get drawnOn => _sketch != 0
      ? DrawnOn.sketch
      : _sheet != 0
      ? DrawnOn.sheet
      : DrawnOn.drawing;

  /// The plan itself shows, not a sheet.
  bool get plans => mode == WorkMode.plan && _sheet == 0;

  /// Something is drawn in 2D: Draft, Plan, a sketch or a sheet.
  bool get draws2d => mode.is2d || _sketch != 0 || _sheet != 0;

  /// Entities of a type where the user is drawing: on the sketch or sheet, or on the floor.
  List<int> here(String type) => document.listIn(type, space);

  bool _disposed = false;

  void _changed() {
    if (_disposed) return;
    if (_sketch != 0 && !document.exists(_sketch)) _sketch = 0;
    if (_sheet != 0 && !document.exists(_sheet)) _sheet = 0;
    if (_assembly != 0 && !document.exists(_assembly)) _assembly = 0;
    if (_floor != 0 && !document.exists(_floor)) _floor = 0;
    notifyListeners();
  }

  /// Call after changing [title], [path] or the dirty state outside an edit.
  void touch() => _changed();

  bool get isDirty => document.isDirty;

  // ------------------------------------------------------------------ queries

  /// The selected entities, in the order they were picked (deleted ones drop out).
  List<int> get selection => [
    for (final id in _selection)
      if (document.exists(id)) id,
  ];
  set selection(List<int> ids) {
    final next = List<int>.unmodifiable(ids.toSet());
    if (listEquals(next, _selection)) return;
    _selection = next;
    _changed();
  }

  /// Picking an object that is in a group picks the whole group.
  bool get wholeGroups => _wholeGroups;
  bool _wholeGroups = true;
  set wholeGroups(bool v) {
    if (v == _wholeGroups) return;
    _wholeGroups = v;
    _changed();
  }

  /// The groups that have any of `ids`.
  List<int> groupsOf(List<int> ids) {
    final groups = document.list('group');
    if (groups.isEmpty || ids.isEmpty) return const [];
    final set = ids.toSet();
    return [
      for (final g in groups)
        if (document.getRefs(g, 'members').any(set.contains)) g,
    ];
  }

  /// `ids` with the rest of their groups.
  List<int> withGroups(List<int> ids) =>
      wholeGroups ? {...ids, for (final g in groupsOf(ids)) ...document.getRefs(g, 'members')}.toList() : ids;

  /// Constraints and projections come with what they are on.
  bool get canGroup {
    final sel = selection;
    if (sel.length < 2 || sel.any((id) => const {'constraint', 'projection'}.contains(document.entityType(id)))) return false;
    final groups = groupsOf(sel);
    return groups.length != 1 || document.getRefs(groups.single, 'members').length != sel.length;
  }

  /// One group of the selection. What was in another group leaves it.
  void group(String label) => _edit(label, () {
    document.setRefs(document.createEntity('group'), 'members', selection);
  });

  /// The groups of what is selected go; their objects stay.
  void ungroup(String label) {
    final groups = groupsOf(selection);
    _edit(label, () => groups.forEach(document.removeEntity));
  }

  /// The style new dimensions get: 0 is the document's own.
  int get dimStyle => _dimStyle != 0 && document.exists(_dimStyle) ? _dimStyle : 0;
  int _dimStyle = 0;
  set dimStyle(int id) {
    if (id == _dimStyle) return;
    _dimStyle = id;
    _changed();
  }

  /// The font new texts get, as a text's `font` names it.
  String get textFont => _textFont.length != 64 || fontNames.containsKey(_textFont) ? _textFont : 'standard';
  String _textFont = 'standard';

  /// The document's own fonts, by the checksum texts name them with.
  Map<String, String> get fontNames => {
    for (final id in document.list('font')) document.getString(id, 'media'): document.entityName(id),
  };

  /// Asks for a font file (the workspace knows how).
  Future<PickedDocument?> Function()? pickFont;

  /// Changes `prop` (`font` or `dim_font`) of [ids]. New texts get the font as well.
  void setFont(String label, List<int> ids, String font, {String prop = 'font'}) {
    if (prop == 'font') _textFont = font;
    edit(label, () {
      for (final id in ids) {
        document.setString(id, prop, font);
      }
    });
  }

  /// Adds a font file to the document and changes [ids] to it, in one step.
  void addFont(String label, List<int> ids, PickedDocument file, {String prop = 'font'}) {
    final font = edit(label, () {
      final media = document.getString(document.addFont(file.bytes!, file.name), 'media');
      for (final id in ids) {
        document.setString(id, prop, media);
      }
      return media;
    });
    if (prop == 'font') _textFont = font;
  }

  /// The one selected entity, or null for none or several.
  int? get selected {
    final sel = selection;
    return sel.length == 1 ? sel.first : null;
  }

  set selected(int? id) => selection = id == null ? const [] : [id];

  List<int> get bodies => document.list('body');

  List<int> get assemblies => document.list('assembly');

  /// Meshes from files.
  List<int> get meshes => document.list('mesh');

  /// Whether anything of a part was made.
  bool get hasPart => bodies.isNotEmpty || meshes.isNotEmpty || document.list('sketch').isNotEmpty;
  List<int> get layers => document.list('layer');
  int get currentLayer => document.getRef(AC_ENTITY_DOCUMENT, 'current_layer').id;
  String get units => document.getString(AC_ENTITY_DOCUMENT, 'units');

  String nameOf(int id) => document.entityName(id);

  /// The colour a body is drawn in: its own, or its layer's when it is "by layer"; and a part of an
  /// assembly, if not in its own, as its body.
  RgbaColour displayColour(int body) {
    final own = document.getColour(body, 'colour');
    if (!own.isByLayer) return own;
    if (document.entityType(body) == 'instance') return displayColour(document.getRef(body, 'body').id);
    final layer = document.getRef(body, 'layer').id;
    return document.exists(layer) ? document.getColour(layer, 'colour') : const RgbaColour(0x808080FF);
  }

  // ------------------------------------------------------------------ edits

  /// Reads what was typed for a number property. A plain value is stored as the value; anything
  /// else (a formula, a variable) binds the property to the expression. Throws if it can't be
  /// read; otherwise call the result inside a transaction.
  void Function() numberSetter(int id, String prop, String text, ExprExpect expect) {
    final plain = expect == ExprExpect.length ? parseLength(text, units) : double.tryParse(text);
    if (plain != null) return () => document.setNumber(id, prop, plain);
    // Check it reads as the right kind of value before binding.
    AiocadCore.instance!.evaluate(text, document: document, expect: expect);
    return () => document.setExpression(id, prop, text);
  }

  /// Adds a box (a body, a sketch and an extrude) on the current layer, beside the other bodies,
  /// and selects it.
  int addBox(String label) {
    final count = bodies.length;
    final id = _edit(label, () => document.addBox(x: count * 150.0));
    selected = id;
    return id;
  }

  /// Adds what was chosen of a 3D file, and selects it.
  void addModel(String label, ModelFile file, ModelChoice choice, String unnamed) {
    final ids = file.addTo(document,
        which: choice.parts, scale: choice.scale, centre: choice.centre, unnamed: unnamed, label: label);
    if (!document.isDisposed && _assembly == 0) mode = WorkMode.part;
    selection = ids;
  }

  /// Adds an empty assembly and shows it.
  int addAssembly(String label, String name) {
    final id = _edit(label, () => document.createEntity('assembly', name: name));
    assembly = id;
    return id;
  }

  /// Adds parts of the assembly that shows, one of each of these bodies, and selects them.
  /// [continues]: see [AiocadDocument.edit].
  void addParts(String label, List<int> bodies, {int continues = 0}) {
    final ids = _edit(label, () => [for (final b in bodies) document.addInstance(_assembly, b)], continues: continues);
    selection = ids;
  }

  /// Starts a sketch on a base plane (`xy`, `xz` or `yz`), moved off it by `offset` (a length or a
  /// formula), or on a flat face, and goes on to draw on it. Throws if the offset can't be read.
  int addSketch(String label, {String plane = 'xy', String offset = '', ShapeRef? face}) {
    // The id is known only once the sketch is there: this checks the text first.
    if (offset.isNotEmpty) numberSetter(0, 'offset', offset, ExprExpect.length);
    final id = _edit(label, () {
      final id = document.createEntity('sketch');
      document.setString(id, 'plane', face == null ? plane : 'face');
      if (face != null) document.setShapes(id, 'face', [face]);
      if (offset.isNotEmpty) numberSetter(id, 'offset', offset, ExprExpect.length)();
      return id;
    });
    sketch = id;
    return id;
  }

  /// Ends drawing on the sketch and selects it, for making something of it.
  void finishSketch() {
    final id = _sketch;
    if (id == 0) return;
    sketch = 0;
    selected = id;
  }

  void setLength(String label, int id, String prop, double mm) => _edit(label, () => document.setNumber(id, prop, mm));

  void rename(String label, int id, String name) => _edit(label, () => document.renameEntity(id, name));

  void setColour(String label, int id, RgbaColour colour) =>
      _edit(label, () => document.setColour(id, 'colour', colour));

  void setLayer(String label, int id, int layer) =>
      _edit(label, () => document.setRef(id, 'layer', EntityRef(layer)));

  /// Deletes a body with everything that made it, a mesh, or a step with those that need it.
  void remove(String label, int id) {
    _edit(label, () {
      final used = _sketchesUsed();
      switch (document.entityType(id)) {
        case 'body':
          document.removeBody(id);
        case 'mesh' || 'instance' || 'mate':
          document.removeEntity(id);
        default:
          document.removeStep(id);
      }
      // Making a feature hid its sketch. Left with none, it shows again.
      for (final sketch in used.difference(_sketchesUsed())) {
        if (document.exists(sketch)) document.setBool(sketch, 'visible', true);
      }
    });
    if (_selection.contains(id)) {
      selection = [
        for (final s in _selection)
          if (s != id) s,
      ];
    }
  }

  /// Sketches that features are made of.
  Set<int> _sketchesUsed() => {
    for (final step in document.steps) ...document.sketchesOf(step),
  };

  /// Erases entities in one transaction. A wall's openings go with it.
  void erase(String label, List<int> ids) {
    if (ids.isEmpty) return;
    final walls = {
      for (final id in ids)
        if (document.exists(id) && document.entityType(id) == 'wall') id,
    };
    final openings = walls.isEmpty
        ? const <int>[]
        : [
            for (final o in document.list('opening'))
              if (walls.contains(document.getRef(o, 'wall').id) && !ids.contains(o)) o,
          ];
    _edit(label, () {
      for (final id in [...openings, ...ids]) {
        if (document.exists(id)) document.removeEntity(id);
      }
    });
    selection = [
      for (final s in _selection)
        if (!ids.contains(s)) s,
    ];
  }

  int addLayer(String label, String name) => _edit(label, () => document.createEntity('layer', name: name));

  void setLayerVisible(String label, int layer, bool visible) =>
      _edit(label, () => document.setBool(layer, 'visible', visible));

  void setCurrentLayer(String label, int layer) =>
      _edit(label, () => document.setRef(AC_ENTITY_DOCUMENT, 'current_layer', EntityRef(layer)));

  void setUnits(String label, String units) =>
      _edit(label, () => document.setString(AC_ENTITY_DOCUMENT, 'units', units));

  void undo() {
    if (document.canUndo) document.undo();
    _changed();
  }

  void redo() {
    if (document.canRedo) document.redo();
    _changed();
  }

  /// One transaction (Draft tools); listeners hear about it at once.
  /// [strict]: constraints that say nothing new are refused. [continues]: see [AiocadDocument.edit].
  R edit<R>(String label, R Function() body, {bool strict = false, int continues = 0}) =>
      _edit(label, body, strict: strict, continues: continues);

  /// One transaction; listeners hear about it at once (engine change events follow later).
  R _edit<R>(String label, R Function() body, {bool strict = false, int continues = 0}) {
    final r = document.edit(label, body, strict: strict, continues: continues);
    _changed();
    return r;
  }

  @override
  void dispose() {
    _disposed = true;
    unawaited(_changes.cancel());
    document.dispose();
    super.dispose();
  }
}
