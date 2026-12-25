// SPDX-License-Identifier: GPL-3.0-or-later
// Putting an assembly together (ADR-024): mates between its parts, made by tapping two faces or two
// round ones, and dragging a part as far as its mates let it.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show Offset;

import '../model/session.dart';
import 'part_controller.dart';

/// What a mate can do, as its property `kind` says it.
enum MateKind {
  /// Two flat faces on each other.
  against,

  /// Two flat faces level with each other, facing the same way.
  level,

  /// Two round faces, circles or straight edges on one line.
  axis,
}

/// Why a tap did nothing for the mate.
enum MatePick { samePart, noAxis, notAlike }

class AssemblyEditor extends ChangeNotifier {
  AssemblyEditor(this.part) {
    part.addListener(_built);
  }

  final PartController part;
  DocumentSession get session => part.session;
  AiocadDocument get _doc => session.document;

  bool _picking = false;
  int _mate = 0;
  ShapeRef? _first;
  String _label = '';
  int _base = 0, _edit = 0;
  bool _changing = false, _isNew = false;

  /// Two things are being picked for a new mate, or a mate is being changed.
  bool get active => _picking || _mate != 0;

  /// The mate being changed, or 0.
  int get mate => _mate;

  /// The first of the two was tapped.
  bool get hasFirst => _first != null;

  MatePick? get problem => _problem;
  MatePick? _problem;

  // ------------------------------------------------------------------ what can be mated

  /// Whether a shape can be held by its plane (false: by its axis), or null: by neither.
  bool? _flat(ShapeRef ref) {
    try {
      return switch (_doc.describeShape(ref).type) {
        'plane' => true,
        'cylinder' || 'cone' || 'torus' || 'circle' || 'line' => false,
        _ => null,
      };
    } on AiocadCoreException {
      return null; // not built, or gone
    }
  }

  bool _ofInstance(ShapeRef r) =>
      (r.kind == 'face' || r.kind == 'edge') && !r.isCut && _doc.exists(r.of) && _doc.entityType(r.of) == 'instance';

  /// Why these two can't be mated, or null.
  MatePick? _mismatch(ShapeRef a, ShapeRef b) {
    if (a.of == b.of) return MatePick.samePart;
    final (p, q) = (_flat(a), _flat(b));
    if (p == null || q == null) return MatePick.noAxis;
    return p == q ? null : MatePick.notAlike;
  }

  /// The two selected faces or edges, if they can be mated.
  (ShapeRef, ShapeRef)? get offered {
    if (session.assembly == 0) return null;
    return switch (part.shapes) {
      [final a, final b] when _ofInstance(a) && _ofInstance(b) && _mismatch(a, b) == null => (a, b),
      _ => null,
    };
  }

  /// What a mate can be changed to.
  List<MateKind> kindsOf(int mate) => _doc.getString(mate, 'kind') == 'axis' ? const [MateKind.axis] : const [MateKind.against, MateKind.level];

  // ------------------------------------------------------------------ start and end

  /// A new mate, named [label] in the undo list: of the two that are selected, else of the next two
  /// that are tapped.
  void start(String label) {
    if (active) done();
    _label = label;
    if (offered case (final a, final b)) return _make(a, b);
    _picking = true;
    _problem = null;
    _first = switch (part.shapes) {
      [final one] when _ofInstance(one) && _flat(one) != null => one,
      _ => null,
    };
    part
      ..clear()
      ..grab = _tapped;
    _mark();
    notifyListeners();
  }

  /// What a tap means: something in front that goes with the first one. Otherwise not the straight
  /// edge of a face, which is easily hit for the face, as few things are mated by one.
  ShapeRef? _meant(List<ShapeHit> hits) {
    final refs = [for (final h in hits) h.ref].where(_ofInstance).toList();
    final face = refs.indexWhere((r) => r.kind == 'face');
    final near = face < 0 ? refs : refs.sublist(0, face + 1); // no further than the first face
    if (_first case final first?) {
      for (final r in near) {
        if (_mismatch(first, r) == null) return r;
      }
    }
    String type(ShapeRef r) {
      try {
        return _doc.describeShape(r).type;
      } on AiocadCoreException {
        return 'other';
      }
    }

    return near.where((r) => !const {'line', 'other', 'sphere'}.contains(type(r))).firstOrNull ?? near.firstOrNull;
  }

  void _tapped(List<ShapeHit> hits) {
    final ref = _meant(hits);
    if (ref == null) return;
    final first = _first;
    _problem = null;
    if (_flat(ref) == null) {
      _problem = MatePick.noAxis;
    } else if (first == null || first.of == ref.of) {
      _first = ref; // another one of the same part instead
    } else if (_mismatch(first, ref) case final why?) {
      _problem = why;
    } else {
      return _make(first, ref);
    }
    _mark();
    notifyListeners();
  }

  void _make(ShapeRef a, ShapeRef b) {
    final flat = _flat(a)!;
    final (p, q) = (_doc.describeShape(a).direction, _doc.describeShape(b).direction);
    // As the parts lie now, so that nothing turns round.
    final along = p.x * q.x + p.y * q.y + p.z * q.z;
    _base = _doc.lastEdit;
    _edit = 0;
    _isNew = true;
    late int made;
    try {
      _apply(() {
        made = _doc.createEntity('mate');
        _doc
          ..setRef(made, 'owner', EntityRef(session.assembly))
          ..setString(made, 'kind', (!flat ? MateKind.axis : along > 0.7 ? MateKind.level : MateKind.against).name)
          ..setShapes(made, 'shapes', [a, b]);
        if (!flat && along < 0) _doc.setBool(made, 'flip', true);
      });
    } on Object {
      _close();
      rethrow;
    }
    _open(made);
  }

  /// Changes a mate there is.
  void open(int mate, String label) {
    if (active) done();
    _label = label;
    _isNew = false;
    _base = _doc.lastEdit;
    _edit = 0;
    _open(mate);
  }

  void _open(int mate) {
    _mate = mate;
    _picking = false;
    _first = null;
    _problem = null;
    part
      ..clear()
      ..grab = (_) {};
    _mark();
    notifyListeners();
  }

  void done() {
    if (!active) return;
    final mate = _mate;
    _close();
    if (mate != 0 && _isNew) session.selected = null;
  }

  /// As if it had never been made, or changed.
  void cancel() {
    if (!active) return;
    final edit = _edit;
    _close();
    if (edit != 0 && _doc.lastEdit == edit) {
      _doc.discardEdit(edit);
      session.touch();
    }
  }

  void _close() {
    _picking = false;
    _mate = 0;
    _first = null;
    _problem = null;
    _edit = 0;
    part
      ..grab = null
      ..marked = null;
    notifyListeners();
  }

  void _mark() => part.marked = _mate != 0 ? _doc.getShapes(_mate, 'shapes') : [?_first];

  /// Something changed that this didn't do: an undo, another panel, another tab.
  void sessionChanged() {
    if (session.assembly == 0) dropped();
    if (!active || _changing) return;
    final gone = session.assembly == 0 || (_mate != 0 && !_doc.exists(_mate)) || (_first != null && !_doc.exists(_first!.of));
    if (gone || (_mate != 0 && _doc.lastEdit != (_edit != 0 ? _edit : _base))) _close();
  }

  // ------------------------------------------------------------------ changes

  /// Changes the mate, as part of the same undo step. Throws, changing nothing, if it is refused.
  void change(void Function() set) {
    _apply(set);
    notifyListeners();
  }

  void _apply(void Function() set) {
    _changing = true;
    try {
      session.edit(_label, set, continues: _edit);
      final last = _doc.lastEdit;
      _edit = last == _base ? 0 : last;
    } finally {
      _changing = false;
    }
  }

  // ------------------------------------------------------------------ dragging

  ({int instance, Point3 from})? _drag;
  Point3? _wanted;
  bool _dragged = false;

  bool get dragging => _drag != null;

  /// Takes a drag that starts on the selected part, unless that is fixed.
  bool beginDrag(Offset at) {
    if (session.assembly == 0 || active || part.editor.active) return false;
    final hit = part.viewport.pick3d(at, radius: 0).firstOrNull;
    if (hit == null || !_doc.exists(hit.owner) || _doc.entityType(hit.owner) != 'instance') return false;
    if (!session.selection.contains(hit.owner) || _doc.getBool(hit.owner, 'fixed')) return false;
    _drag = (instance: hit.owner, from: hit.point);
    _wanted = null;
    _dragged = false;
    return true;
  }

  /// It goes along the plane of the screen.
  void dragTo(Offset at) {
    final d = _drag, camera = part.viewport.view3d.value;
    if (d == null || camera == null) return;
    final (eye, ray) = camera.ray(at);
    double dot(Point3 a, Point3 b) => a.x * b.x + a.y * b.y + a.z * b.z;
    final facing = dot(ray, camera.forward);
    if (facing < 1e-3) return;
    final off = (x: d.from.x - eye.x, y: d.from.y - eye.y, z: d.from.z - eye.z);
    final t = dot(off, camera.forward) / facing;
    _wanted = (x: eye.x + ray.x * t, y: eye.y + ray.y * t, z: eye.z + ray.z * t);
    if (!_doc.partBusy) _send(); // else once the last one shows
  }

  void _send() {
    final d = _drag, to = _wanted;
    if (d == null || to == null || !_doc.exists(d.instance)) return;
    _wanted = null;
    _dragged = true;
    _doc.dragPart(d.instance, d.from, to);
  }

  /// Keeps where it is, as one edit called [label].
  void drop(String label) {
    if (_drag == null) return;
    _send();
    final moved = _dragged;
    _drag = null;
    if (moved && _doc.dropPart(label)) session.touch();
  }

  /// The drag is over and nothing of it is kept.
  void dropped() {
    if (_drag == null) return;
    _drag = null;
    _wanted = null;
    if (_dragged && !_doc.isDisposed) _doc.dropPart(null);
  }

  void _built() {
    if (_drag != null && _wanted != null && !_doc.isDisposed) _send();
  }

  @override
  void dispose() {
    part.removeListener(_built);
    super.dispose();
  }
}
