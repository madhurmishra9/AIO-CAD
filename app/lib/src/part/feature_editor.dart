// SPDX-License-Identifier: GPL-3.0-or-later
// Making and changing the features of a part. A feature exists from the moment it is started, so
// what the view shows is the real result; all changes until Done are one undo step, and Cancel
// leaves nothing of them.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show Offset;

import '../model/session.dart';
import '../model/units.dart';
import 'part_controller.dart';

enum FeatureKind { extrude, revolve, fillet, chamfer, shell, combine }

/// Something that can be made of what is selected.
final class FeatureOffer {
  const FeatureOffer(this.kind, {this.sketch = 0, this.body = 0, this.tool = 0, this.axisLine = 0, this.shapes = const []});

  final FeatureKind kind;
  final int sketch, body, tool, axisLine;
  final List<ShapeRef> shapes;
}

/// What fits the selection: sketches and their areas can be extruded and revolved, edges rounded
/// and cut, a solid opened at faces, and two bodies combined.
List<FeatureOffer> featureOffers(AiocadDocument doc, List<int> selection, List<ShapeRef> shapes) {
  List<FeatureOffer> ofSketch(int sketch, List<ShapeRef> areas, [int axisLine = 0]) => [
    if (axisLine == 0) FeatureOffer(FeatureKind.extrude, sketch: sketch, shapes: areas),
    FeatureOffer(FeatureKind.revolve, sketch: sketch, shapes: areas, axisLine: axisLine),
  ];
  FeatureOffer combine(Iterable<int> two) => FeatureOffer(FeatureKind.combine, body: two.first, tool: two.last);

  if (shapes.isEmpty) {
    final types = {for (final id in selection) doc.entityType(id)};
    if (types.length != 1) return const [];
    return switch (types.single) {
      'sketch' when selection.length == 1 && curveTypes.any((t) => doc.listIn(t, selection.single).isNotEmpty) =>
        ofSketch(selection.single, const []),
      'body' when selection.length == 2 => [combine(selection)],
      _ => const [],
    };
  }
  final kinds = {for (final r in shapes) r.kind};
  final areas = [
    for (final r in shapes)
      if (r.kind == 'area') r,
  ];
  if (areas.isNotEmpty) {
    if ({for (final r in areas) r.of}.length != 1) return const [];
    final sketch = areas.first.of;
    if (kinds.length == 1) return ofSketch(sketch, areas);
    // With one straight line of the sketch: turned about it.
    if (kinds.difference({'area', 'curve'}).isEmpty && shapes.length == areas.length + 1) {
      final line = shapes.firstWhere((r) => r.kind == 'curve').of;
      if (doc.entityType(line) == 'line' && doc.getRef(line, 'owner').id == sketch) return ofSketch(sketch, areas, line);
    }
    return const [];
  }
  if (kinds.contains('curve')) return const [];
  final bodies = {for (final r in shapes) r.of};
  if (bodies.length == 2) return [combine(bodies)];
  if (bodies.length != 1 || kinds.length != 1) return const [];
  return kinds.single == 'edge'
      ? [
          FeatureOffer(FeatureKind.fillet, body: bodies.single, shapes: shapes),
          FeatureOffer(FeatureKind.chamfer, body: bodies.single, shapes: shapes),
        ]
      : [FeatureOffer(FeatureKind.shell, body: bodies.single, shapes: shapes)];
}

/// Entities that can enclose an area.
const curveTypes = ['line', 'circle', 'arc', 'ellipse', 'spline', 'polyline'];

/// Why a tap on the solid does nothing for the feature.
enum PickProblem { ownShape }

class FeatureEditor extends ChangeNotifier {
  FeatureEditor(this.part) {
    part.addListener(_built);
  }

  final PartController part;
  DocumentSession get session => part.session;
  AiocadDocument get _doc => session.document;

  int _step = 0;

  /// The feature being made or changed, or 0.
  int get step => _step;
  bool get active => _step != 0;
  bool _isNew = false;
  bool get isNew => _isNew;
  String _label = '';

  /// The document's last edit when this began, and the one that this is (0: nothing changed yet).
  int _base = 0, _edit = 0;
  bool _changing = false;

  /// What was selected before, for after a cancel.
  (List<int>, List<ShapeRef>) _selected = (const [], const []);

  String get type => active ? _doc.entityType(_step) : '';

  /// The last tap that didn't fit.
  PickProblem? get problem => _problem;
  PickProblem? _problem;

  // ------------------------------------------------------------------ start and end

  /// Starts the feature, named [label] in the undo list. Throws if it can't exist.
  void start(FeatureOffer offer, String label) {
    if (active) done();
    _label = label;
    _isNew = true;
    _base = _doc.lastEdit;
    _edit = 0;
    late int made;
    _apply(() {
      final id = made = _doc.createEntity(offer.kind.name);
      switch (offer.kind) {
        case FeatureKind.extrude || FeatureKind.revolve:
          _doc.setRef(id, 'sketch', EntityRef(offer.sketch));
          if (offer.shapes.isNotEmpty) _doc.setShapes(id, 'areas', offer.shapes);
          final on = _bodyUnder(offer.sketch);
          _doc.setString(id, 'result', on == 0 ? 'new' : 'add');
          _doc.setRef(id, 'body', EntityRef(on == 0 ? _doc.createEntity('body') : on));
          if (offer.kind == FeatureKind.revolve) {
            _doc.setString(id, 'axis', offer.axisLine == 0 ? 'y' : 'line');
            if (offer.axisLine != 0) _doc.setRef(id, 'axis_line', EntityRef(offer.axisLine));
          }
        case FeatureKind.fillet || FeatureKind.chamfer:
          _doc
            ..setRef(id, 'body', EntityRef(offer.body))
            ..setShapes(id, 'edges', offer.shapes);
        case FeatureKind.shell:
          _doc
            ..setRef(id, 'body', EntityRef(offer.body))
            ..setShapes(id, 'faces', offer.shapes);
        case FeatureKind.combine:
          _doc
            ..setRef(id, 'body', EntityRef(offer.body))
            ..setRef(id, 'tool', EntityRef(offer.tool));
      }
    });
    _open(made);
  }

  /// The body whose face a sketch is on, if it has a solid.
  int _bodyUnder(int sketch) {
    if (_doc.getString(sketch, 'plane') != 'face') return 0;
    final body = _doc.getShapes(sketch, 'face').single.of;
    return part.state.bodies.contains(body) ? body : 0;
  }

  /// Changes a feature there is.
  void open(int step, String label) {
    if (active) done();
    _label = label;
    _isNew = false;
    _base = _doc.lastEdit;
    _edit = 0;
    _open(step);
  }

  void _open(int step) {
    _step = step;
    _wantsTarget = false;
    _problem = null;
    _selected = (session.selection, part.shapes);
    part
      ..clear()
      ..grab = _tapped;
    _show();
  }

  /// Keeps the feature. Its sketch has done its work and is hidden.
  void done() {
    if (!active) return;
    _hideSketch();
    final body = _doc.getRef(_step, 'body').id;
    _close();
    session.selected = body;
  }

  void _hideSketch() {
    if (!_isNew || !const ['extrude', 'revolve'].contains(type)) return;
    final sketch = _doc.getRef(_step, 'sketch').id;
    if (sketch != session.sketch && _doc.getBool(sketch, 'visible')) {
      _apply(() => _doc.setBool(sketch, 'visible', false));
    }
  }

  /// As if it had never been started, or its changes had never been made.
  void cancel() {
    if (!active) return;
    final edit = _edit;
    _close();
    if (edit != 0 && _doc.lastEdit == edit) {
      _doc.discardEdit(edit);
      session.touch();
    }
    part.select(_selected.$2, _selected.$1);
  }

  void _close() {
    _step = 0;
    _drag = null;
    _wanted = null;
    part
      ..grab = null
      ..marked = null;
    notifyListeners();
  }

  /// Something changed that this didn't do: an undo, another panel, a sketch being opened.
  void sessionChanged() {
    if (!active || _changing) return;
    if (!_doc.exists(_step) || _doc.lastEdit != (_edit != 0 ? _edit : _base)) {
      _close();
    } else if (session.sketch != 0 || session.mode != WorkMode.part) {
      // Off to something else: the feature stays.
      _hideSketch();
      _close();
    } else {
      _show();
    }
  }

  // ------------------------------------------------------------------ changes

  /// Changes the feature, as part of the same undo step. Throws, changing nothing, if it is refused.
  void change(void Function() set) {
    _apply(set);
    _problem = null;
    _show();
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

  /// What the result does: `new`, `add`, `cut` or `keep`. A new body is made for `new`; one made for
  /// this feature alone goes again.
  void setResult(String result) {
    final was = _doc.getString(_step, 'result');
    if (result == was) return;
    change(() {
      final own = _doc.getRef(_step, 'body').id;
      _doc.setString(_step, 'result', result);
      if (result == 'new') {
        _doc.setRef(_step, 'body', EntityRef(_doc.createEntity('body')));
      } else if (was == 'new') {
        final others = targets;
        if (others.isEmpty) return;
        _doc.setRef(_step, 'body', EntityRef(others.last));
        final alone = !_doc.steps.any((s) => s != _step && _doc.entityType(s) != 'sketch' && _doc.getRef(s, 'body').id == own);
        if (alone) _doc.removeEntity(own);
      }
    });
  }

  /// The bodies that steps before this one made: those it can work on.
  List<int> get targets {
    final out = <int>{};
    for (final s in _doc.steps) {
      if (s == _step) break;
      if (_doc.entityType(s) != 'sketch') out.add(_doc.getRef(s, 'body').id);
    }
    return out.toList();
  }

  /// "Up to face" was chosen and the face hasn't been tapped yet: the feature is as it was.
  bool get wantsTarget => _wantsTarget;
  bool _wantsTarget = false;

  String get extent => _wantsTarget ? 'to_face' : _doc.getString(_step, 'extent');
  set extent(String e) {
    if (e == 'to_face' && _doc.getShapes(_step, 'target').isEmpty) {
      _wantsTarget = true;
      notifyListeners();
      return;
    }
    _wantsTarget = false;
    change(() => _doc.setString(_step, 'extent', e));
  }

  /// The straight lines of a revolve's sketch.
  List<int> get axisLines => _doc.listIn('line', _doc.getRef(_step, 'sketch').id);

  void setAxis(String axis, [int line = 0]) => change(() {
    _doc.setString(_step, 'axis', axis);
    if (line != 0) _doc.setRef(_step, 'axis_line', EntityRef(line));
  });

  /// The property that taps add to and take from.
  String? get _references => switch (type) {
    'extrude' || 'revolve' => 'areas',
    'fillet' || 'chamfer' => 'edges',
    'shell' => 'faces',
    _ => null,
  };
  List<ShapeRef> get references => _references == null ? const [] : _doc.getShapes(_step, _references!);

  /// Lets go of an edge, face or area.
  void drop(ShapeRef ref) => _toggle(ref);

  /// Back to every closed outline of the sketch.
  void allAreas() => change(() => _doc.setShapes(_step, 'areas', const []));

  // Whether a name was given by this step or a later one: the feature can't work on that.
  bool _tooNew(ShapeRef ref) {
    final steps = _doc.steps;
    final from = steps.indexOf(_step);
    return RegExp(r'(?:^|[&<])(\d+)(?=[/<])')
        .allMatches(ref.name)
        .any((m) => steps.indexOf(int.parse(m[1]!)) >= from);
  }

  void _tapped(List<ShapeHit> hits) {
    if (hits.isEmpty) return;
    _problem = null;
    final body = _doc.getRef(_step, 'body').id;
    ShapeHit? first(bool Function(ShapeHit) fits) => hits.where(fits).firstOrNull;

    if (_wantsTarget || (type == 'extrude' && extent == 'to_face')) {
      final face = first((h) => h.ref.kind == 'face');
      if (face == null) return;
      if (_tooNew(face.ref)) return _refuse();
      _wantsTarget = false;
      change(() {
        _doc
          ..setShapes(_step, 'target', [face.ref])
          ..setString(_step, 'extent', 'to_face');
      });
      return;
    }
    if (type == 'combine') {
      final other = first((h) => h.owner != body && targets.contains(h.owner));
      if (other != null) change(() => _doc.setRef(_step, 'tool', EntityRef(other.owner)));
      return;
    }
    if (type == 'extrude' || type == 'revolve') {
      final sketch = _doc.getRef(_step, 'sketch').id;
      final hit = first((h) => h.owner == sketch);
      if (hit?.ref.kind == 'curve') {
        if (type == 'revolve' && _doc.entityType(hit!.ref.of) == 'line') setAxis('line', hit.ref.of);
        return;
      }
      if (hit != null) _toggle(hit.ref);
      return;
    }
    final kind = type == 'shell' ? 'face' : 'edge';
    final hit = first((h) => h.ref.kind == kind && h.owner == body);
    if (hit == null) return;
    if (_tooNew(hit.ref)) return _refuse();
    _toggle(hit.ref);
  }

  void _refuse() {
    _problem = PickProblem.ownShape;
    notifyListeners();
  }

  void _toggle(ShapeRef ref) {
    bool same(ShapeRef r) => r.kind == ref.kind && r.of == ref.of && r.name == ref.name && r.around == ref.around;
    final had = references;
    final next = had.any(same)
        ? [
            for (final r in had)
              if (!same(r)) r,
          ]
        : [...had, ref];
    if (next.isEmpty && type != 'extrude' && type != 'revolve') return; // it needs one
    change(() => _doc.setShapes(_step, _references!, next));
  }

  // ------------------------------------------------------------------ what shows

  void _show() {
    part.marked = [
      ...references,
      if (type == 'extrude' && extent == 'to_face') ..._doc.getShapes(_step, 'target'),
      if (type == 'revolve' && _doc.getString(_step, 'axis') == 'line')
        ShapeRef(kind: 'curve', of: _doc.getRef(_step, 'axis_line').id, name: ''),
      if (type == 'combine') ShapeRef(kind: 'body', of: _doc.getRef(_step, 'tool').id, name: ''),
    ];
    _readHandle();
    notifyListeners();
  }

  void _built() {
    if (!active) return;
    _send();
    _readHandle();
    part.viewport.followCamera(); // the first solid is framed
    notifyListeners();
  }

  // ------------------------------------------------------------------ the handle

  PartHandle? _handle;

  /// Where the feature's main size can be dragged. Null if it has none, or a formula has it.
  PartHandle? get handle => _drag?.handle ?? _handle;

  void _readHandle() {
    final h = _wantsTarget ? null : _doc.partHandle(_step);
    _handle = h == null || _doc.getExpression(_step, h.property).isNotEmpty ? null : h;
  }

  /// The size as shown at the handle: while it is dragged below zero, negative.
  double get handleValue => _wanted ?? _drag?.value ?? _doc.getNumber(_step, _handle!.property);

  _Drag? _drag;
  double? _wanted;

  bool beginDrag(Offset at) {
    final h = handle, camera = part.viewport.view3d.value;
    if (h == null || camera == null) return false;
    final value = _doc.getNumber(_step, h.property);
    final grab = h.under(camera, at, near: value);
    if (grab == null) return false;
    _drag = _Drag(
      h,
      camera,
      value,
      grab,
      _nice(h, camera, value),
      reverse: type == 'extrude' || type == 'revolve' ? _doc.getBool(_step, 'reverse') : false,
      result: type == 'extrude' ? _doc.getString(_step, 'result') : '',
    );
    return true;
  }

  /// A round step of about 4 pixels, in the document's unit.
  double _nice(PartHandle h, Camera3D camera, double value) {
    final a = camera.project(h.at(value)), b = camera.project(h.at(value + 1));
    final pixels = a == null || b == null ? 1.0 : math.max((b - a).distance, 1e-6);
    if (h.angle) return const [1.0, 5.0, 15.0].firstWhere((s) => s * pixels >= 4, orElse: () => 15);
    final unit = parseLength('1', session.units == 'ft-in' ? 'in' : session.units) ?? 1;
    final least = 4 / pixels / unit;
    final ten = math.pow(10, (math.log(least) / math.ln10).floor()).toDouble();
    for (final m in const [1, 2, 5]) {
      if (ten * m >= least) return ten * m * unit;
    }
    return ten * 10 * unit;
  }

  void dragTo(Offset at) {
    final d = _drag;
    if (d == null) return;
    final under = d.handle.under(d.camera, at, near: d.value);
    if (under == null) return;
    final value = ((d.from + under - d.grab) / d.nice).round() * d.nice;
    if (value == d.value) return;
    d.value = value;
    _wanted = value;
    _send();
    notifyListeners();
  }

  void endDrag() {
    _send(now: true);
    _drag = null;
    if (active) _show();
  }

  // One at a time, always the latest: an edit cancels the rebuild before it, so sending them all
  // would show nothing until the finger rests.
  void _send({bool now = false}) {
    final d = _drag, value = _wanted;
    if (d == null || value == null || (!now && _doc.partBusy)) return;
    _wanted = null;
    final p = d.handle.property;
    try {
      _apply(() {
        if (type == 'extrude' || type == 'revolve') {
          // Past zero it goes the other way: into the body it cuts, out of it it adds.
          final back = value < 0;
          _doc.setBool(_step, 'reverse', d.reverse != back);
          if (d.result == 'add' || d.result == 'cut') {
            _doc.setString(_step, 'result', !back ? d.result : (d.result == 'add' ? 'cut' : 'add'));
          }
          _doc.setNumber(_step, p, d.handle.angle ? math.min(math.max(value.abs(), d.nice), 360) : math.max(value.abs(), d.nice));
        } else {
          _doc.setNumber(_step, p, math.max(value, d.nice));
        }
      });
    } on AiocadCoreException {
      // Out of range: the last size stays.
    }
  }

  @override
  void dispose() {
    part.removeListener(_built);
    super.dispose();
  }
}

class _Drag {
  _Drag(this.handle, this.camera, this.from, this.grab, this.nice, {required this.reverse, required this.result})
    : value = from;

  /// As it was when the drag began.
  final PartHandle handle;
  final Camera3D camera;
  final double from, grab, nice;
  final bool reverse;
  final String result;
  double value;
}
