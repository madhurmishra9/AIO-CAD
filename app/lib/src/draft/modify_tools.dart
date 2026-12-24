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
