// SPDX-License-Identifier: GPL-3.0-or-later
// Modify tools (M2 step 9): erase, move, copy, rotate, scale, mirror, offset, trim, extend,
// fillet. Objects come from the selection made before the tool starts (noun-verb) or from a
// "Select objects" phase; each edit is one transaction over the core's edit operations.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'tools.dart';

/// A tool that works on the selected objects: it asks for them first if nothing is selected.
abstract class SelectionTool extends DraftTool {
  SelectionTool(super.host) : _selected = host.session.selection.isNotEmpty;

  bool _selected;

  List<int> get objects => host.session.selection;

  @override
  bool get selecting => !_selected;

  /// The selection is complete (Enter, or a selection made before the tool started).
  void selected() {}

  @override
  void enter() {
    if (_selected) return finish();
    if (objects.isEmpty) return finish();
    _selected = true;
    selected();
  }

  String get selectPrompt => l.promptSelectObjects;
}

class EraseTool extends SelectionTool {
  EraseTool(super.host) {
    if (!selecting) _erase();
  }

  @override
  DraftToolKind get kind => DraftToolKind.erase;
  @override
  String get name => l.toolErase;
  @override
  String get prompt => selectPrompt;
  @override
  Point2? get lastPoint => null;

  void _erase() {
    host.session.erase(name, objects);
    finish();
  }

  @override
  void selected() => _erase();

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

enum TransformKind { move, copy, rotate, scale }

/// Move and Copy (base point, second point; Copy repeats), Rotate (base point, angle) and
/// Scale (base point, factor). Typed numbers are an angle in degrees or a factor.
class TransformTool extends SelectionTool {
  TransformTool(super.host, this.mode);

  final TransformKind mode;
  Point2? _base;

  @override
  DraftToolKind get kind => switch (mode) {
    TransformKind.move => DraftToolKind.move,
    TransformKind.copy => DraftToolKind.copy,
    TransformKind.rotate => DraftToolKind.rotate,
    TransformKind.scale => DraftToolKind.scale,
  };

  @override
  String get name => switch (mode) {
    TransformKind.move => l.toolMove,
    TransformKind.copy => l.toolCopy,
    TransformKind.rotate => l.toolRotate,
    TransformKind.scale => l.toolScale,
  };

  @override
  String get prompt {
    if (selecting) return selectPrompt;
    if (_base == null) return l.promptBasePoint;
    return switch (mode) {
      TransformKind.move || TransformKind.copy => l.promptSecondPoint,
      TransformKind.rotate => l.promptRotation,
      TransformKind.scale => l.promptScaleFactor,
    };
  }

  @override
  Point2? get lastPoint => _base;

  Affine2 _map(Point2 to) {
    final b = _base!;
    final d = to - b;
    return switch (mode) {
      TransformKind.move || TransformKind.copy => Affine2.translate(d),
      TransformKind.rotate => Affine2.rotate(math.atan2(d.y, d.x), b),
      TransformKind.scale => Affine2.scale(math.sqrt(d.x * d.x + d.y * d.y), b),
    };
  }

  void _apply(Affine2 m) {
    final copy = mode == TransformKind.copy;
    final ids = objects;
    final out = host.session.edit(name, () => doc.transform(ids, m, copy: copy));
    if (!copy) {
      host.session.selection = out;
      finish();
    }
  }

  @override
  void point(Point2 p) {
    if (selecting) return;
    if (_base == null) {
      _base = p;
      return;
    }
    if (p == _base && mode != TransformKind.copy && mode != TransformKind.move) return;
    if (mode == TransformKind.scale && p == _base) throw StateError(l.draftScalePositive);
    _apply(_map(p));
  }

  @override
  void value(double v, Point2 cursor) {
    final b = _base;
    if (b == null || mode == TransformKind.move || mode == TransformKind.copy) return super.value(v, cursor);
    if (mode == TransformKind.rotate) return _apply(Affine2.rotate(v * math.pi / 180, b));
    if (!(v > 0)) throw StateError(l.draftScalePositive);
    _apply(Affine2.scale(v, b));
  }

  @override
  ExprExpect get valueExpect => _base == null
      ? ExprExpect.length
      : switch (mode) {
          TransformKind.rotate => ExprExpect.angle,
          TransformKind.scale => ExprExpect.number,
          _ => ExprExpect.length,
        };

  @override
  List<Preview> preview(Point2 cursor) {
    final b = _base;
    return b == null ? const [] : [PreviewLine(b, cursor)];
  }
}

/// Mirror: two points on the mirror line, then keep or erase the source.
class MirrorTool extends SelectionTool {
  MirrorTool(super.host);

  Point2? _first, _second;

  @override
  DraftToolKind get kind => DraftToolKind.mirror;
  @override
  String get name => l.toolMirror;
  @override
  String get prompt {
    if (selecting) return selectPrompt;
    if (_first == null) return l.promptMirrorFirst;
    if (_second == null) return l.promptMirrorSecond;
    return l.promptEraseSource;
  }

  @override
  List<ToolOption> get options =>
      _second == null ? const [] : [ToolOption('Yes', l.optionYes), ToolOption('No', l.optionNo)];
  @override
  Point2? get lastPoint => _second ?? _first;

  void _mirror({required bool eraseSource}) {
    final a = _first!, b = _second!;
    final ids = objects;
    final out = host.session.edit(name, () => doc.mirror(ids, a, b, copy: !eraseSource));
    host.session.selection = out;
    finish();
  }

  @override
  void point(Point2 p) {
    if (selecting || _second != null) return;
    if (_first == null) {
      _first = p;
    } else if (p != _first) {
      _second = p;
    }
  }

  @override
  bool option(String text) {
    if (_second == null) return false;
    if (ToolOption('Yes', l.optionYes).matches(text)) {
      _mirror(eraseSource: true);
      return true;
    }
    if (ToolOption('No', l.optionNo).matches(text)) {
      _mirror(eraseSource: false);
      return true;
    }
    return false;
  }

  @override
  void enter() {
    if (_second != null) return _mirror(eraseSource: false);
    super.enter();
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final a = _first;
    if (a == null) return const [];
    return [PreviewLine(a, _second ?? cursor)];
  }
}

/// Offset: a distance (remembered), then repeatedly an object and the side to offset it to.
class OffsetTool extends DraftTool {
  OffsetTool(super.host);

  static double? lastDistance;

  double? _distance;
  int? _source;

  @override
  DraftToolKind get kind => DraftToolKind.offset;
  @override
  String get name => l.toolOffset;
  @override
  String get prompt {
    if (_distance == null) {
      final last = lastDistance;
      return last == null ? l.promptOffsetDistance : l.promptOffsetDistanceLast(_trim(last));
    }
    return _source == null ? l.promptOffsetObject : l.promptOffsetSide;
  }

  static String _trim(double v) => v.toStringAsFixed(3).replaceFirst(RegExp(r'\.?0+$'), '');

  @override
  Point2? get lastPoint => null;

  @override
  bool get picksEntity => _distance != null && _source == null;

  @override
  void value(double v, Point2 cursor) {
    if (_distance != null) return;
    if (!(v > 0)) throw StateError(l.draftDistancePositive);
    _distance = lastDistance = v;
  }

  @override
  void enter() {
    if (_distance == null && lastDistance != null) {
      _distance = lastDistance;
      return;
    }
    finish();
  }

  @override
  void pickEntity(int id, Point2 at) => _source = id;

  @override
  void point(Point2 p) {
    final src = _source, d = _distance;
    if (src == null || d == null) return;
    _source = null;
    host.session.edit(name, () => doc.offset(src, d, p));
  }

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// Chamfer: the distances from the corner, then two lines or two sides of a polyline; or all of its
/// corners.
class ChamferTool extends DraftTool {
  ChamferTool(super.host);

  static double first = 0, second = 0;

  /// 1, 2: the distance being asked for.
  int _asking = first == 0 && second == 0 ? 1 : 0;
  bool _all = false;
  ({int id, Point2 at})? _picked;

  @override
  DraftToolKind get kind => DraftToolKind.chamfer;
  @override
  String get name => l.toolChamfer;

  String get _distances => '${OffsetTool._trim(first)}, ${OffsetTool._trim(second)}';

  @override
  String get prompt => switch (_asking) {
    1 => l.promptChamferDistance(OffsetTool._trim(first)),
    2 => l.promptChamferSecondDistance(OffsetTool._trim(first)),
    _ when _all => l.promptChamferAll(_distances),
    _ => _picked == null ? l.promptChamferFirst(_distances) : l.promptChamferSecond,
  };

  @override
  List<ToolOption> get options => _picked == null && _asking == 0
      ? [ToolOption('Distance', l.optionDistance), if (!_all) ToolOption('All', l.optionAllCorners)]
      : const [];
  @override
  Point2? get lastPoint => null;
  @override
  bool get picksEntity => _asking == 0;

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'All') {
        _all = true;
        if (first == 0 && second == 0) _asking = 1; // there is nothing to cut with yet
      } else {
        _asking = 1;
      }
      return true;
    }
    return false;
  }

  @override
  void value(double v, Point2 cursor) {
    if (_asking == 0) return;
    if (v < 0) throw StateError(l.draftDistanceNotNegative);
    if (_asking == 1) {
      first = v;
      _asking = 2;
    } else {
      second = v;
      _asking = 0;
    }
  }

  @override
  void enter() => switch (_asking) {
    1 || 2 => value(first, Point2.zero), // the distance as it was, and the second like the first
    _ => finish(),
  };

  @override
  void pickEntity(int id, Point2 at) {
    if (_all) {
      final (cut: _, :left) = host.session.edit(name, () => doc.chamferAll(id, first, second));
      finish();
      if (left > 0) onAsync?.call(l.chamferCornersLeft(left));
      return;
    }
    final one = _picked;
    if (one == null) {
      _picked = (id: id, at: at);
      return;
    }
    host.session.edit(name, () => doc.chamfer(one.id, one.at, id, at, first, second));
    finish();
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => _picked == null ? const [] : [PreviewMark(_picked!.at)];
}

/// Break: an object, then the two places to take the piece between out of it; or one, to make two of it.
class BreakTool extends DraftTool {
  BreakTool(super.host);

  int _target = 0;
  Point2? _first;

  @override
  DraftToolKind get kind => DraftToolKind.breakAt;
  @override
  String get name => l.toolBreak;
  @override
  String get prompt => _target == 0
      ? l.promptBreakObject
      : _first == null
      ? l.promptBreakFirst
      : l.promptBreakSecond;
  @override
  List<ToolOption> get options => _first == null ? const [] : [ToolOption('One', l.optionOnePoint)];
  @override
  Point2? get lastPoint => _first;
  @override
  bool get tracks => false;
  @override
  bool get picksEntity => _target == 0;

  @override
  void pickEntity(int id, Point2 at) {
    if (!const {'line', 'arc', 'circle', 'ellipse', 'spline', 'polyline'}.contains(doc.entityType(id))) {
      throw StateError(l.draftPickCurve);
    }
    _target = id;
  }

  void _breakAt(Point2 a, Point2 b) {
    host.session.edit(name, () => doc.breakAt(_target, a, b));
    finish();
  }

  @override
  void point(Point2 p) {
    if (_first case final first?) return _breakAt(first, p);
    _first = p;
  }

  @override
  bool option(String text) {
    if (options.any((o) => o.matches(text))) {
      _breakAt(_first!, _first!);
      return true;
    }
    return false;
  }

  @override
  void enter() {
    if (_first case final first?) return _breakAt(first, first);
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) => [
    if (_first case final first?) PreviewMark(first),
    if (_target != 0) PreviewMark(cursor),
  ];
}

/// Joins lines in line, arcs of one circle, or objects whose ends touch.
class JoinTool extends SelectionTool {
  JoinTool(super.host) {
    if (!selecting) selected();
  }

  @override
  DraftToolKind get kind => DraftToolKind.join;
  @override
  String get name => l.toolJoin;
  @override
  String get prompt => selectPrompt;
  @override
  Point2? get lastPoint => null;

  @override
  void selected() {
    final ids = objects;
    finish();
    final joined = host.session.edit(name, () => doc.join(ids));
    host.session.selection = joined.objects;
    if (joined.left > 0) throw StateError(l.joinLeft(joined.left)); // it says so, though the others are joined
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// Match properties: the object to copy the look of, then the ones to give it to. Objects selected
/// before are the ones that get it; a single one is what they get it from.
class MatchTool extends DraftTool {
  MatchTool(super.host) {
    final chosen = host.session.selection;
    if (chosen.length == 1) {
      _source = chosen.single;
      host.session.selection = const [];
    } else {
      _targets = chosen;
    }
  }

  int _source = 0;
  List<int> _targets = const [];

  @override
  DraftToolKind get kind => DraftToolKind.matchProperties;
  @override
  String get name => l.toolMatch;
  @override
  String get prompt => _source == 0 ? l.promptMatchSource : l.promptMatchTargets;
  @override
  Point2? get lastPoint => null;
  @override
  bool get picksEntity => _source == 0;
  @override
  bool get selecting => _source != 0;

  void _match() {
    final targets = _targets;
    host.session.edit(name, () => doc.match(_source, targets));
    finish();
  }

  @override
  void pickEntity(int id, Point2 at) {
    _source = id;
    if (_targets.isEmpty) {
      host.session.selection = const [];
    } else {
      _match();
    }
  }

  @override
  void enter() {
    _targets = host.session.selection;
    if (_source == 0 || _targets.isEmpty) return finish();
    _match();
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// Trim or Extend in quick mode: every visible drawing is a cutting edge or boundary. Each
/// pick is one transaction, until Enter.
class TrimExtendTool extends DraftTool {
  TrimExtendTool(super.host, {required this.extend});

  final bool extend;

  @override
  DraftToolKind get kind => extend ? DraftToolKind.extend : DraftToolKind.trim;
  @override
  String get name => extend ? l.toolExtend : l.toolTrim;
  @override
  String get prompt => extend ? l.promptExtendObject : l.promptTrimObject;
  @override
  Point2? get lastPoint => null;
  @override
  bool get picksEntity => true;

  @override
  void pickEntity(int id, Point2 at) {
    if (extend) {
      final done = host.session.edit(name, () => doc.extend(id, at));
      // Nothing in reach: the empty transaction records no undo step.
      if (!done) throw StateError(l.draftNothingToExtendTo);
    } else {
      host.session.edit(name, () => doc.trim(id, at));
    }
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// Breaks polylines into lines and arcs, and blocks into their objects. Constraints stay with the
/// pieces they are about.
class ExplodeTool extends SelectionTool {
  ExplodeTool(super.host) {
    if (!selecting) selected();
  }

  @override
  DraftToolKind get kind => DraftToolKind.explode;
  @override
  String get name => l.toolExplode;
  @override
  String get prompt => selectPrompt;
  @override
  Point2? get lastPoint => null;

  @override
  void selected() {
    final ids = [
      for (final id in objects)
        if (const {'polyline', 'insert'}.contains(doc.entityType(id))) id,
    ];
    finish();
    if (ids.isEmpty) throw StateError(l.draftNothingToExplode);
    host.session.selection = host.session.edit(name, () => doc.explode(ids));
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// Adds a corner to a polyline where it is clicked, or removes the one nearest the click.
class VertexTool extends DraftTool {
  VertexTool(super.host, {required this.add});

  final bool add;

  @override
  DraftToolKind get kind => add ? DraftToolKind.addVertex : DraftToolKind.removeVertex;
  @override
  String get name => add ? l.toolAddVertex : l.toolRemoveVertex;
  @override
  String get prompt => add ? l.promptAddVertex : l.promptRemoveVertex;
  @override
  Point2? get lastPoint => null;
  @override
  bool get picksEntity => true;

  @override
  void pickEntity(int id, Point2 at) {
    if (doc.entityType(id) != 'polyline') throw StateError(l.draftPickPolyline);
    host.session.edit(name, () {
      if (add) {
        doc.insertVertex(id, at);
      } else {
        doc.removeVertex(id, int.parse(doc.nearestPart(id, at).part.substring(1)));
      }
    });
    host.session.selection = [id]; // its grips show the corners
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// Fillet: [Radius] option, then two objects.
class FilletTool extends DraftTool {
  FilletTool(super.host);

  static double radius = 0;

  bool _askingRadius = false;
  bool _all = false;
  ({int id, Point2 at})? _first;

  @override
  DraftToolKind get kind => DraftToolKind.fillet;
  @override
  String get name => l.toolFillet;
  @override
  String get prompt {
    if (_askingRadius) return l.promptFilletRadius;
    if (_all) return l.promptFilletAll(OffsetTool._trim(radius));
    return _first == null ? l.promptFilletFirst(OffsetTool._trim(radius)) : l.promptFilletSecond;
  }

  @override
  List<ToolOption> get options => _first == null && !_askingRadius
      ? [ToolOption('Radius', l.optionRadius), if (!_all) ToolOption('All', l.optionAllCorners)]
      : const [];
  @override
  Point2? get lastPoint => null;
  @override
  bool get picksEntity => !_askingRadius;

  @override
  bool option(String text) {
    if (_first == null && ToolOption('Radius', l.optionRadius).matches(text)) {
      _askingRadius = true;
      return true;
    }
    if (_first == null && !_all && ToolOption('All', l.optionAllCorners).matches(text)) {
      _all = true;
      _askingRadius = radius == 0; // there is nothing to round with yet
      return true;
    }
    return false;
  }

  @override
  void value(double v, Point2 cursor) {
    if (!_askingRadius) return;
    if (v < 0) throw StateError(l.draftRadiusNotNegative);
    radius = v;
    _askingRadius = false;
  }

  @override
  void pickEntity(int id, Point2 at) {
    if (_all) {
      final (rounded: _, :left) = host.session.edit(name, () => doc.filletAll(id, radius));
      finish();
      if (left > 0) onAsync?.call(l.filletCornersLeft(left));
      return;
    }
    final first = _first;
    if (first == null) {
      _first = (id: id, at: at);
      return;
    }
    host.session.edit(name, () => doc.fillet(first.id, first.at, id, at, radius));
    finish();
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}
