// SPDX-License-Identifier: GPL-3.0-or-later
// Part mode's side of the active document: the state of its solids as they are rebuilt, and which
// faces, edges and bodies are selected in the 3D view.
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show Offset;

import '../model/session.dart';
import 'assembly_editor.dart';
import 'feature_editor.dart';
import 'section_view.dart';

class PartController extends ChangeNotifier {
  PartController(this._session, {required this.viewport}) {
    _attach();
  }

  final AiocadViewportController viewport;

  /// The feature being made or changed.
  late final editor = FeatureEditor(this);

  /// Mates between the parts of an assembly, and dragging those.
  late final assembly = AssemblyEditor(this);

  /// The plane that cuts the view open.
  late final section = SectionView(this);

  /// Rebuilds shorter than this don't show, so that small edits don't flicker.
  static const patience = Duration(milliseconds: 300);

  DocumentSession _session;
  DocumentSession get session => _session;
  set session(DocumentSession s) {
    if (s == _session) return;
    editor.done();
    assembly
      ..done()
      ..dropped();
    section.close();
    _detach();
    _session = s;
    _attach();
    notifyListeners();
  }

  StreamSubscription<int>? _builds;
  Timer? _timer;
  int _revision = -1;
  bool _disposed = false;

  PartState _state = const PartState();

  /// The solids as last built; a little behind the document while [busy].
  PartState get state => _state;

  bool _busy = false;

  /// Newer solids have been on their way for a while.
  bool get busy => _busy;
  double _progress = 0;
  double get progress => _progress;

  void _attach() {
    _session.addListener(_sessionChanged);
    _builds = _session.document.builds.listen((_) => _built());
    _revision = -1;
    _shapes = const [];
    _hovered = null;
    _state = _session.document.partState;
    _sessionChanged();
  }

  void _detach() {
    _measuring?.cancel();
    _measuring = null;
    _measurement = null;
    _measured = const [];
    _session.removeListener(_sessionChanged);
    unawaited(_builds?.cancel());
    _setBusy(false);
  }

  void _sessionChanged() {
    final doc = _session.document;
    if (_disposed || doc.isDisposed) return;
    editor.sessionChanged();
    assembly.sessionChanged();
    // Selecting something elsewhere (the list, a new body) lets go of the faces and edges.
    final selection = _session.selection;
    if (!listEquals(selection, _shownSelection)) {
      _shownSelection = selection;
      if (!_picking) _shapes = const [];
      _highlight();
      notifyListeners();
    }
    if (doc.revision == _revision) return;
    _revision = doc.revision;
    if (_timer == null && doc.partBusy) _timer = Timer(patience, _poll);
  }

  void _built() {
    final doc = _session.document;
    if (_disposed || doc.isDisposed) return;
    _state = doc.partState;
    if (!doc.partBusy) {
      _setBusy(false);
      _dropGone();
      _measure();
    }
    notifyListeners();
  }

  /// Faces and edges that the solids no longer have aren't selected any more.
  void _dropGone() {
    bool there(ShapeRef r) {
      if (r.kind != 'face' && r.kind != 'edge') return _session.document.exists(r.of);
      try {
        _session.document.describeShape(r);
        return true;
      } on AiocadCoreException {
        return false;
      }
    }

    if (_shapes.isEmpty) return;
    final left = [for (final r in _shapes) if (there(r)) r];
    if (left.length == _shapes.length) return;
    _select(left);
  }

  /// Selects these faces, edges, areas and curves, or without any these [bodies] and sketches.
  void select(List<ShapeRef> shapes, List<int> bodies) {
    _picking = true;
    try {
      _shapes = List.unmodifiable(shapes);
      _session.selection = bodies;
    } finally {
      _picking = false;
    }
    _highlight();
    if (!_disposed) notifyListeners();
  }

  void _select(List<ShapeRef> shapes) => select(shapes, [for (final r in shapes) ?_owners[r]]);

  void _poll() {
    _timer = null;
    final doc = _session.document;
    if (_disposed || doc.isDisposed) return;
    if (!doc.partBusy) {
      _setBusy(false);
      return;
    }
    _setBusy(true);
    _progress = doc.partProgress;
    _timer = Timer(const Duration(milliseconds: 150), _poll);
    notifyListeners();
  }

  void _setBusy(bool on) {
    if (!on) {
      _timer?.cancel();
      _timer = null;
      _progress = 0;
    }
    if (on == _busy) return;
    _busy = on;
    viewport.dimmed = on;
    if (!_disposed) notifyListeners();
  }

  // ------------------------------------------------------------------ selection

  List<int> _shownSelection = const [];
  List<ShapeRef> _shapes = const [];
  ShapeRef? _hovered;
  bool _picking = false;

  /// The selected faces, edges, areas and curves. Without any, whole bodies are selected
  /// ([DocumentSession.selection]).
  List<ShapeRef> get shapes => _shapes;

  /// Instead of selecting, taps in the view give this all that is there, from front to back.
  void Function(List<ShapeHit> hits)? grab;

  /// Highlighted instead of what is selected.
  List<ShapeRef>? get marked => _marked;
  set marked(List<ShapeRef>? shapes) {
    _marked = shapes;
    if (!_disposed) _showShapes();
  }

  List<ShapeRef>? _marked;
  final _owners = <ShapeRef, int>{};

  /// Selects what is at a point of the 3D view: a visible edge near it, or the face. `add` adds
  /// it to the selection or takes it out. Nothing there: nothing is selected.
  void pickAt(Offset at, {bool add = false, double radius = 8}) {
    final hits = viewport.pick3d(at, radius: radius);
    if (grab case final grab?) {
      return grab([
        for (final h in hits)
          if (!h.ref.isCut) h,
      ]);
    }
    final hit = hits.firstOrNull;
    if (hit == null) {
      if (!add) clear();
      return;
    }
    final next = !add
        ? [hit.ref]
        : _shapes.contains(hit.ref)
        ? [
            for (final r in _shapes)
              if (r != hit.ref) r,
          ]
        : [..._shapes, hit.ref];
    if (hit.ref.kind == 'body') return selectAt(hit.ref, add: add); // a mesh from a file has no faces
    if (!add) _owners.clear();
    _owners[hit.ref] = hit.owner;
    _select(next);
  }

  void clear() {
    _shapes = const [];
    _hovered = null;
    _session.selection = const [];
    _highlight();
    notifyListeners();
  }

  /// What the mouse is over (null: it left).
  void hoverAt(Offset? at) {
    final ref = at == null ? null : viewport.pick3d(at, radius: 5).firstOrNull?.ref;
    if (ref == _hovered) return;
    _hovered = ref;
    _showShapes();
  }

  /// Taps add to the selection, as with a keyboard's Ctrl or Shift: for touch screens.
  bool get several => _several;
  bool _several = false;
  set several(bool on) {
    _several = on;
    notifyListeners();
  }

  /// All that is at a point of the view, from front to back, each once: edges and faces, also those
  /// behind others, and the bodies they are of.
  List<ShapeRef> allAt(Offset at, {double radius = 8}) {
    final hits = viewport.pick3d(at, radius: radius);
    final refs = <ShapeRef>{for (final h in hits) h.ref};
    for (final h in hits) {
      _owners[h.ref] = h.owner;
      if (h.ref.kind == 'face' || h.ref.kind == 'edge') refs.add(bodyRef(h.owner));
    }
    return [...refs];
  }

  static ShapeRef bodyRef(int body) => ShapeRef(kind: 'body', of: body, name: '');

  /// Selects one of [allAt].
  void selectAt(ShapeRef ref, {bool add = false}) {
    if (ref.kind == 'body') {
      return select(const [], [
        if (add && _shapes.isEmpty)
          for (final id in _session.selection)
            if (id != ref.of) id,
        if (!add || _shapes.isNotEmpty || !_session.selection.contains(ref.of)) ref.of,
      ]);
    }
    _select([
      if (add)
        for (final r in _shapes)
          if (r != ref) r,
      ref,
    ]);
  }

  /// Highlighted as if the mouse were over it, while it is chosen from a list.
  set peeked(ShapeRef? ref) {
    if (ref == _hovered || _disposed) return;
    _hovered = ref;
    _showShapes();
  }

  // ------------------------------------------------------------------ sizes

  PartMeasurement? _measurement;

  /// The sizes of what is selected; null while they are worked out, or if it has none.
  PartMeasurement? get measurement => _measurement;
  AiocadJob<PartMeasurement>? _measuring;
  List<ShapeRef> _measured = const [];

  /// Faces and edges, or bodies with a solid.
  List<ShapeRef> get _measurable {
    final doc = _session.document;
    if (_shapes.isNotEmpty) {
      return _shapes.every((r) => r.kind == 'face' || r.kind == 'edge') ? _shapes : const [];
    }
    final ids = _session.selection;
    bool sized(int id) => switch (doc.entityType(id)) {
      'body' => _state.bodies.contains(id),
      'mesh' => !_state.meshProblems.containsKey(id),
      'instance' => _state.bodies.contains(doc.getRef(id, 'body').id) && _state.assemblies[doc.getRef(id, 'owner').id]?.places[id] != null,
      _ => false,
    };
    return ids.every((id) => doc.exists(id) && sized(id))
        ? [for (final id in ids) bodyRef(id)]
        : const [];
  }

  void _measure() {
    final doc = _session.document;
    if (_disposed || doc.isDisposed) return;
    final of = _measurable;
    if (!listEquals(of, _measured)) _measurement = null; // else it stays until there are new ones
    _measured = of;
    _measuring?.cancel();
    _measuring = null;
    if (of.isEmpty || doc.partBusy) return; // once they are built, this is called again
    final job = _measuring = doc.measure(of);
    unawaited(
      job.result.then<PartMeasurement?>((m) => m, onError: (Object _) => null).then((m) {
        if (_disposed || _measuring != job) return;
        _measuring = null;
        _measurement = m;
        notifyListeners();
      }),
    );
  }

  void _highlight() {
    _measure();
    _showShapes();
  }

  void _showShapes() {
    final doc = _session.document;
    viewport.setShapes(
      selected: _marked != null
          ? _marked!
          : _shapes.isNotEmpty
          ? _shapes
          : [
              for (final id in _shownSelection)
                if (doc.exists(id))
                  ...switch (doc.entityType(id)) {
                    'sketch' => [ShapeRef(kind: 'sketch', of: id, name: '')],
                    'body' || 'mesh' || 'instance' => [bodyRef(id)],
                    'mate' => doc.getShapes(id, 'shapes'),
                    _ => const [],
                  },
            ],
      hovered: [?_hovered],
    );
  }

  @override
  void dispose() {
    _disposed = true;
    editor.dispose();
    assembly.dispose();
    section.dispose();
    _detach();
    super.dispose();
  }
}
