// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';

import '../services/recovery_store.dart';
import 'units.dart';

/// Box properties edited as lengths (millimetres in the engine), in panel order.
const boxLengthProps = ['width', 'depth', 'height', 'x', 'y', 'z'];

/// Part mode (3D, the M1 box primitive) or Draft mode (2D drawing). Plan mode arrives in M3.
/// Part (3D boxes), Draft (2D drawing) and Plan (walls, openings and rooms, drawn in 2D).
enum WorkMode { part, draft, plan }

/// Draft and Plan both work in the 2D view, with the same tools for drawing and editing.
extension WorkModeView on WorkMode {
  bool get is2d => this != WorkMode.part;
}

/// Entity types drawn in Draft mode.
const draftTypes = [
  'line', 'circle', 'arc', 'ellipse', 'spline', 'polyline', 'point', 'text', 'dimension', 'hatch', 'insert', //
];

/// Plan mode objects (ADR-019).
const planTypes = ['wall', 'opening', 'room', 'column', 'plot', 'north_arrow'];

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

  void dismissImportReport() {
    importReport = null;
    _changed();
  }

  /// Revision written by the last autosave (to skip unchanged documents).
  int autosavedRevision = -1;

  late final StreamSubscription<int> _changes;
  List<int> _selection = const [];
  WorkMode? _mode;

  /// Until changed: Plan for documents with plan objects and no boxes, Draft for documents with
  /// drawing entities and no boxes, Part otherwise.
  WorkMode get mode => _mode ??= boxes.isNotEmpty
      ? WorkMode.part
      : planTypes.any((t) => document.list(t).isNotEmpty)
      ? WorkMode.plan
      : draftTypes.any((t) => document.list(t).isNotEmpty)
      ? WorkMode.draft
      : WorkMode.part;
  set mode(WorkMode m) {
    if (m == _mode) return;
    _mode = m;
    _changed();
  }

  bool _disposed = false;

  void _changed() {
    if (!_disposed) notifyListeners();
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

  /// The one selected entity, or null for none or several.
  int? get selected {
    final sel = selection;
    return sel.length == 1 ? sel.first : null;
  }

  set selected(int? id) => selection = id == null ? const [] : [id];

  List<int> get boxes => document.list('box');
  List<int> get layers => document.list('layer');
  int get currentLayer => document.getRef(AC_ENTITY_DOCUMENT, 'current_layer').id;
  String get units => document.getString(AC_ENTITY_DOCUMENT, 'units');

  String nameOf(int id) => document.entityName(id);

  /// The colour a box is drawn in: its own, or its layer's when it is "by layer".
  RgbaColour displayColour(int box) {
    final own = document.getColour(box, 'colour');
    if (!own.isByLayer) return own;
    final layer = document.getRef(box, 'layer').id;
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

  /// Adds a box on the current layer, beside the existing ones, and selects it.
  int addBox(String label, String name) {
    final count = boxes.length;
    final id = _edit(label, () {
      final id = document.createEntity('box', name: name);
      document.setNumber(id, 'x', count * 150.0);
      return id;
    });
    selected = id;
    return id;
  }

  void setLength(String label, int id, String prop, double mm) => _edit(label, () => document.setNumber(id, prop, mm));

  void rename(String label, int id, String name) => _edit(label, () => document.renameEntity(id, name));

  void setColour(String label, int id, RgbaColour colour) =>
      _edit(label, () => document.setColour(id, 'colour', colour));

  void setBoxLayer(String label, int box, int layer) =>
      _edit(label, () => document.setRef(box, 'layer', EntityRef(layer)));

  void remove(String label, int id) {
    _edit(label, () => document.removeEntity(id));
    if (_selection.contains(id)) {
      selection = [
        for (final s in _selection)
          if (s != id) s,
      ];
    }
  }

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
  /// [strict]: constraints that say nothing new are refused.
  R edit<R>(String label, R Function() body, {bool strict = false}) => _edit(label, body, strict: strict);

  /// One transaction; listeners hear about it at once (engine change events follow later).
  R _edit<R>(String label, R Function() body, {bool strict = false}) {
    final r = document.edit(label, body, strict: strict);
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
