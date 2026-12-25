// SPDX-License-Identifier: GPL-3.0-or-later
// Leaders, hole notes, centre marks, centre lines, tables and fields (M6, ADR-022).
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../draft/tools.dart';
import 'on_view.dart';

/// A note with a line to what it is about: the tip, points, then Enter and the text.
class LeaderTool extends DraftTool {
  LeaderTool(super.host);

  Held? _tip;
  final _points = <Point2>[];

  @override
  DraftToolKind get kind => DraftToolKind.leader;
  @override
  String get name => l.toolLeader;
  @override
  String get prompt => switch (_points.length) {
    0 => l.promptLeaderTip,
    1 => l.promptLeaderNext,
    _ => l.promptLeaderText,
  };
  @override
  Point2? get lastPoint => _points.lastOrNull;

  @override
  void point(Point2 p) {
    if (_points.isEmpty) {
      final h = heldAt(this, p, snap, curves: false);
      _tip = h;
      // A corner is where it is; on an edge or a round face, the leader ends where it was clicked.
      _points.add(h.kind == SheetShapeKind.point ? h.a : p);
      return;
    }
    if (p == _points.last) throw StateError(l.draftSamePoint);
    _points.add(p);
  }

  @override
  void enter() {
    if (_points.length < 2) return finish();
    runAsync(() async {
      final said = await host.askText(doc.getNumber(host.session.sheet, 'text_height'));
      if (said != null) {
        create('leader', (id) {
          putOn(doc, id, _tip!.view, _points, [_tip!]);
          doc
            ..setString(id, 'text', said.text)
            ..setNumber(id, 'height', said.height)
            // On a surface, a dot; at an edge, an arrow.
            ..setString(id, 'tip', _tip!.kind == null ? 'dot' : 'arrow');
        });
      }
      finish();
    });
  }

  @override
  List<Preview> preview(Point2 cursor) => _points.isEmpty
      ? heldAt(this, cursor, snap, curves: false).preview
      : [PreviewPolyline([..._points, cursor])];
}

/// The step that drilled what [shape] is of, or 0.
int holeOf(AiocadDocument doc, ShapeRef? shape) {
  if (shape == null) return 0;
  final steps = [for (final m in RegExp(r'(?:^|[<&])(\d+)[/<#?]').allMatches(shape.name)) int.parse(m[1]!)];
  return steps.where((id) => doc.exists(id) && doc.entityType(id) == 'hole').fold(0, math.max);
}

/// What a hole is, as drawings say it ("4 × ⌀5.5 THRU"), kept right when the hole changes.
class HoleNoteTool extends DraftTool {
  HoleNoteTool(super.host);

  Held? _hole;

  @override
  DraftToolKind get kind => DraftToolKind.holeNote;
  @override
  String get name => l.toolHoleNote;
  @override
  String get prompt => _hole == null ? l.promptHoleNote : l.promptHoleNoteAt;
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  /// The hole at [p]: its edge, its side, or its middle. What is nearest counts, as on a small screen
  /// a finger reaches several.
  Held? _holeAt(Point2 p) {
    for (final reach in const [0.1, 0.25, 0.5, 1.0]) {
      final h = heldAt(this, p, null, reach: reach);
      if (h.shape?.kind == 'vertex' || holeOf(doc, h.shape) == 0) continue;
      if (h.isCircle || h.radius > 0 || h.kind == SheetShapeKind.point) return h;
    }
    return null;
  }

  /// Where the arrow ends when the text is at [p].
  Point2 _tip(Point2 p) {
    final h = _hole!;
    if (h.kind == SheetShapeKind.point) return h.a; // the view knows how large it is
    if (h.isCircle) return h.a + ((p - h.a).length == 0 ? const Point2(1, 0) : (p - h.a).unit) * h.radius;
    final along = (h.b - h.a).unit, t = (p - h.a).dot(along).clamp(0, (h.b - h.a).length);
    return h.a + along * t.toDouble();
  }

  @override
  void point(Point2 p) {
    if (_hole == null) {
      _hole = _holeAt(p) ?? (throw StateError(l.holeNotePick));
      return;
    }
    if (_tip(p) == p) throw StateError(l.draftSamePoint);
    create('leader', (id) {
      putOn(doc, id, _hole!.view, [_tip(p), p], [_hole!]);
      doc
        ..setString(id, 'note', 'hole')
        ..setNumber(id, 'height', doc.getNumber(host.session.sheet, 'text_height'));
    });
    _hole = null;
  }

  @override
  void enter() => finish();

  @override
  List<Preview> preview(Point2 cursor) {
    if (_hole != null) return [..._hole!.preview, PreviewLine(_tip(cursor), cursor)];
    return _holeAt(cursor)?.preview ?? const [];
  }
}

/// Centre marks on circles, and centre lines along round faces seen from the side, until Enter.
class CentreMarkTool extends DraftTool {
  CentreMarkTool(super.host);

  @override
  DraftToolKind get kind => DraftToolKind.centreMark;
  @override
  String get name => l.toolCentreMark;
  @override
  String get prompt => l.promptCentreMark;
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  @override
  void point(Point2 p) {
    final h = heldAt(this, p, null);
    final axis = h.isLine && h.radius > 0;
    if (!h.isCircle && !axis) throw StateError(l.dimPickHole);
    create('centre_mark', (id) {
      doc.setString(id, 'kind', axis ? 'line' : 'mark');
      putOn(doc, id, h.view, axis ? [h.a, h.b] : [h.a, h.a + Point2(h.radius, 0)], [h]);
    });
  }

  @override
  void enter() => finish();

  @override
  List<Preview> preview(Point2 cursor) {
    final h = heldAt(this, cursor, null);
    return h.isCircle || h.radius > 0 ? h.preview : const [];
  }
}

/// A centre line: halfway between two edges, or through two holes or corners.
class CentreLineTool extends DraftTool {
  CentreLineTool(super.host);

  Held? _first;

  @override
  DraftToolKind get kind => DraftToolKind.centreLine;
  @override
  String get name => l.toolCentreLine;
  @override
  String get prompt => _first == null ? l.promptCentreFirst : l.promptCentreSecond;
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  @override
  void point(Point2 p) {
    final h = heldAt(this, p, null);
    final first = _first;
    if (h.kind == null || (h.shape == null && h.anchor == null)) throw StateError(l.dimPickEdge);
    // A corner of a part can be measured from, but a centre line keeps to edges and holes.
    if (h.shape?.kind == 'vertex') throw StateError(l.promptCentreFirst);
    if (first == null) {
      _first = h;
      return;
    }
    if (h.view?.id != first.view?.id) throw StateError(l.dimSameView);
    if (h.same(first)) throw StateError(l.draftSamePoint);
    if (first.isLine != h.isLine) throw StateError(l.centreLineKinds);
    var a = first.a, b = h.a;
    if (h.isLine) {
      final along = (first.b - first.a).dot(h.b - h.a) >= 0;
      a = (first.a + (along ? h.a : h.b)) * 0.5;
      b = (first.b + (along ? h.b : h.a)) * 0.5;
    }
    if ((a - b).length < 1e-9) throw StateError(l.draftSamePoint);
    create('centre_mark', (id) {
      doc.setString(id, 'kind', 'line');
      putOn(doc, id, h.view, [a, b], [first, h]);
    });
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) => [...?_first?.preview, ...heldAt(this, cursor, null).preview];
}

/// A table: empty, or filled in from the plan's rooms, the part's bodies or the parts of an assembly.
class TableTool extends DraftTool {
  TableTool(super.host);

  /// "", "rooms", "bodies" or "assembly", as the table's own property says it.
  String source = '';

  /// Which assembly.
  int _of = 0;
  late final _assemblies = host.session.assemblies;

  @override
  DraftToolKind get kind => DraftToolKind.table;
  @override
  String get name => l.toolTable;
  @override
  String get prompt => switch (source) {
    'rooms' => l.promptTableRooms,
    'bodies' => l.promptTableBodies,
    'assembly' => l.promptTableAssembly(host.session.nameOf(_of)),
    _ => l.promptTable,
  };
  @override
  List<ToolOption> get options => [
    if (source != '') ToolOption('Empty', l.optionTableEmpty),
    if (source != 'rooms') ToolOption('Rooms', l.optionTableRooms),
    if (source != 'bodies') ToolOption('Bodies', l.optionTableBodies),
    if (_assemblies.isNotEmpty && (source != 'assembly' || _assemblies.length > 1))
      ToolOption('Assembly', l.optionTableAssembly),
  ];
  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'Assembly') _of = _assemblies[(_assemblies.indexOf(_of) + 1) % _assemblies.length];
      source = switch (o.keyword) {
        'Rooms' => 'rooms',
        'Bodies' => 'bodies',
        'Assembly' => 'assembly',
        _ => '',
      };
      return true;
    }
    return false;
  }

  @override
  Point2? get lastPoint => null;

  @override
  void point(Point2 p) {
    final id = create('table', (id) {
      final height = doc.getNumber(host.session.sheet, 'text_height');
      // With what they are made of and weigh, if it is known of one.
      final parts = switch (source) {
        'bodies' => doc.list('body'),
        'assembly' => [for (final i in doc.listIn('instance', _of)) doc.getRef(i, 'body').id],
        _ => const <int>[],
      };
      final ofParts = source == 'bodies' || source == 'assembly';
      final weighs = parts.any((b) => doc.getNumber(b, 'density') > 0);
      final columns = [
        if (ofParts) 6 * height,
        16 * height,
        12 * height,
        if (!ofParts || weighs) 12 * height,
        if (weighs) 12 * height,
      ];
      const rows = 4;
      doc
        ..setPoint(id, 'position', p)
        ..setNumber(id, 'height', height)
        ..setString(id, 'source', source)
        ..setRef(id, 'of', EntityRef(source == 'assembly' ? _of : 0))
        ..setNumbers(id, 'columns', columns)
        ..setNumbers(id, 'rows', List.filled(rows, 2.8 * height))
        ..setStrings(id, 'cells', List.filled(columns.length * rows, ''));
    });
    host.session.selected = id;
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) => [PreviewMark(cursor)];
}

/// A text of a block that every place of the block can say differently, as in a title block.
class FieldTool extends DraftTool {
  FieldTool(super.host);

  @override
  DraftToolKind get kind => DraftToolKind.field;
  @override
  String get name => l.toolField;
  @override
  String get prompt => l.promptField;
  @override
  Point2? get lastPoint => null;

  @override
  void point(Point2 p) {
    runAsync(() async {
      final tag = await host.askName(l.fieldNameTitle, '');
      if (tag != null) {
        final id = create('field', (id) {
          doc
            ..setPoint(id, 'position', p)
            ..setNumber(id, 'height', newTextHeight(host.session))
            ..setString(id, 'tag', tag);
        });
        host.session.selected = id;
      }
      finish();
    });
  }

  @override
  List<Preview> preview(Point2 cursor) => [PreviewMark(cursor)];
}
