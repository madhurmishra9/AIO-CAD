// SPDX-License-Identifier: GPL-3.0-or-later
// Part mode's side of the active document: the state of its solids as they are rebuilt, and which
// faces, edges and bodies are selected in the 3D view.
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show Offset;

import '../model/session.dart';

class PartController extends ChangeNotifier {
  PartController(this._session, {required this.viewport}) {
    _attach();
  }

  final AiocadViewportController viewport;

  /// Rebuilds shorter than this don't show, so that small edits don't flicker.
  static const patience = Duration(milliseconds: 300);

  DocumentSession _session;
  DocumentSession get session => _session;
  set session(DocumentSession s) {
    if (s == _session) return;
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
    _session.removeListener(_sessionChanged);
    unawaited(_builds?.cancel());
    _setBusy(false);
  }

  void _sessionChanged() {
    final doc = _session.document;
    if (_disposed || doc.isDisposed) return;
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
    if (!doc.partBusy) _setBusy(false);
    notifyListeners();
  }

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

  /// Selects what is at a point of the 3D view: a visible edge near it, or the face. `add` adds
  /// it to the selection or takes it out. Nothing there: nothing is selected.
  void pickAt(Offset at, {bool add = false, double radius = 8}) {
    final hit = viewport.pick3d(at, radius: radius).firstOrNull;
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
    _picking = true;
    try {
      _shapes = List.unmodifiable(next);
      _session.selection = [if (next.isNotEmpty) hit.owner];
    } finally {
      _picking = false;
    }
    _highlight();
    notifyListeners();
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
    _highlight();
  }

  void _highlight() {
    final doc = _session.document;
    viewport.setShapes(
      selected: _shapes.isNotEmpty
          ? _shapes
          : [
              for (final id in _shownSelection)
                if (doc.exists(id))
                  if (doc.entityType(id) case final t && ('body' || 'sketch')) ShapeRef(kind: t, of: id, name: ''),
            ],
      hovered: [?_hovered],
    );
  }

  @override
  void dispose() {
    _disposed = true;
    _detach();
    super.dispose();
  }
}
