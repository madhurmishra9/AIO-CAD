// SPDX-License-Identifier: GPL-3.0-or-later
// Cutting the 3D view open by a plane that can be dragged. It is on screen only: the document
// doesn't change.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show Offset;

import 'feature_editor.dart' show niceStep;
import 'part_controller.dart';

/// Which plane cuts: across an axis, or along a flat face.
enum SectionAcross { x, y, z, face }

class SectionView extends ChangeNotifier {
  SectionView(this.part) {
    part.addListener(_built);
  }

  final PartController part;
  AiocadDocument get _doc => part.session.document;

  bool get active => _active;
  bool _active = false;

  SectionAcross get across => _across;
  SectionAcross _across = SectionAcross.y;

  /// Which side is taken away: that the axis points to, or the other.
  bool get flipped => _flipped;
  bool _flipped = false;

  /// Where along the axis (or how far off the face) it cuts.
  double get position => _position;
  double _position = 0;

  // The plane's direction, and a point of it at position 0 in the middle of the part.
  Point3 _normal = (x: 0, y: -1, z: 0), _origin = (x: 0, y: 0, z: 0);

  /// The one flat face that is selected, if any.
  ShapeRef? get face {
    if (part.shapes case [final ShapeRef f] when f.kind == 'face' && !f.isCut) {
      try {
        if (_doc.describeShape(f).type == 'plane') return f;
      } on AiocadCoreException {
        // Not there yet, or no more.
      }
    }
    return null;
  }

  /// Cuts through the middle, across the axis that is most towards the eye, whose near half goes.
  void open() {
    final box = part.state.box;
    if (box == null) return;
    final camera = part.viewport.view3d.value;
    _active = true;
    if (camera == null) return cutAcross(SectionAcross.y);
    final towards = [-camera.forward.x, -camera.forward.y, -camera.forward.z];
    var axis = 0;
    for (var i = 1; i < 3; i++) {
      if (towards[i].abs() > towards[axis].abs() + 1e-6) axis = i;
    }
    _flipped = towards[axis] < 0;
    cutAcross(SectionAcross.values[axis], flipped: _flipped);
  }

  /// Through the middle of the part, or through the selected face.
  void cutAcross(SectionAcross across, {bool flipped = false}) {
    final box = part.state.box;
    if (box == null) return;
    final (low, high) = box;
    final Point3 mid = (x: (low.x + high.x) / 2, y: (low.y + high.y) / 2, z: (low.z + high.z) / 2);
    switch (across) {
      case SectionAcross.x:
        _normal = (x: 1, y: 0, z: 0);
        _origin = (x: 0, y: mid.y, z: mid.z);
        _position = mid.x;
      case SectionAcross.y:
        _normal = (x: 0, y: 1, z: 0);
        _origin = (x: mid.x, y: 0, z: mid.z);
        _position = mid.y;
      case SectionAcross.z:
        _normal = (x: 0, y: 0, z: 1);
        _origin = (x: mid.x, y: mid.y, z: 0);
        _position = mid.z;
      case SectionAcross.face:
        final f = face;
        if (f == null) return;
        final info = _doc.describeShape(f);
        _normal = info.direction;
        _origin = info.point;
        _position = 0;
    }
    _across = across;
    _flipped = flipped;
    _changed();
  }

  void flip() {
    _flipped = !_flipped;
    _changed();
  }

  set position(double value) {
    _position = value;
    _changed();
  }

  void close() {
    if (!_active) return;
    _active = false;
    _wanted = false;
    _drag = null;
    if (!_doc.isDisposed) _doc.setSection(null);
    notifyListeners();
  }

  void _changed() {
    _send();
    notifyListeners();
  }

  // ------------------------------------------------------------------ the handle

  PartHandle get handle => PartHandle(
    angle: false,
    property: '',
    point: _origin,
    direction: _normal,
    axis: _origin,
    scale: 1,
  );

  ({Camera3D camera, double from, double grab, double nice})? _drag;

  void beginDrag(Offset at) {
    final camera = part.viewport.view3d.value;
    final grab = camera == null ? null : handle.under(camera, at);
    if (grab == null) return;
    _drag = (camera: camera!, from: _position, grab: grab, nice: niceStep(handle, camera, _position, part.session.units));
  }

  void dragTo(Offset at) {
    final d = _drag;
    if (d == null) return;
    final under = handle.under(d.camera, at);
    if (under == null) return;
    final value = ((d.from + under - d.grab) / d.nice).round() * d.nice;
    if (value == _position) return;
    _position = value;
    _send(ifIdle: true);
    notifyListeners();
  }

  void endDrag() {
    if (_drag == null) return;
    _drag = null;
    _send();
  }

  // While it is dragged only the latest is sent, once the one before it shows.
  bool _wanted = false;
  void _send({bool ifIdle = false}) {
    _wanted = ifIdle && _doc.partBusy;
    if (_wanted) return;
    final p = _position, n = _normal, s = _flipped ? -1.0 : 1.0;
    _doc.setSection((
      point: (x: _origin.x + p * n.x, y: _origin.y + p * n.y, z: _origin.z + p * n.z),
      direction: (x: s * n.x, y: s * n.y, z: s * n.z),
    ));
  }

  void _built() {
    if (!_active) return;
    if (_wanted) _send(ifIdle: true);
    notifyListeners();
  }

  @override
  void dispose() {
    part.removeListener(_built);
    super.dispose();
  }
}
