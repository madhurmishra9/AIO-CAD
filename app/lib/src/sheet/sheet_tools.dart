// SPDX-License-Identifier: GPL-3.0-or-later
// Tools for placing views on a sheet (M6, ADR-022): of the part, beside another view, cut open, and
// of the drawing or plan.
import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../../l10n/app_localizations.dart';
import '../draft/tools.dart';

/// The directions a part is looked at from, with their names.
List<(String, String)> viewDirections(AppLocalizations l) => [
  ('front', l.viewFront),
  ('back', l.viewBack),
  ('left', l.viewLeft),
  ('right', l.viewRight),
  ('top', l.viewTop),
  ('bottom', l.viewBottom),
  ('iso', l.view3d),
];

Point2 _middle(({Point2 min, Point2 max}) a) => (a.min + a.max) * 0.5;

PreviewPolyline viewOutline(({Point2 min, Point2 max}) a, [Point2 by = Point2.zero]) => PreviewPolyline([
  a.min + by,
  Point2(a.max.x, a.min.y) + by,
  a.max + by,
  Point2(a.min.x, a.max.y) + by,
], closed: true);

/// Places are where the pointer is: views have nothing to snap to each other with.
abstract class _PlaceTool extends DraftTool {
  _PlaceTool(super.host);

  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => false;

  void place(int Function() make) {
    final id = host.session.edit(name, make);
    host.session.selected = id;
  }
}

/// A view of the part or an assembly, from a direction given as an option.
class PartViewTool extends _PlaceTool {
  PartViewTool(super.host) {
    if (host.session.bodies.isEmpty) throw StateError(l.sheetNoPart);
  }

  String _direction = 'front';

  /// Which assembly, or 0 for the bodies: that of the sheet's last view, if it is of one.
  late int _of = [
    for (final v in doc.listIn('view', host.session.sheet))
      if (doc.getString(v, 'kind') != 'model') doc.getRef(v, 'assembly').id,
  ].lastOrNull ?? 0;
  late final _all = [0, ...host.session.assemblies];

  @override
  String? get info => _all.length < 2 ? null : (_of == 0 ? l.sheetModel : host.session.nameOf(_of));

  @override
  DraftToolKind get kind => DraftToolKind.partView;
  @override
  String get name => l.toolPartView;
  @override
  String get prompt => l.promptPartView(viewDirections(l).firstWhere((d) => d.$1 == _direction).$2);
  @override
  List<ToolOption> get options => [
    for (final (id, label) in viewDirections(l))
      if (id != _direction) ToolOption(id, label, short: id == 'back' || id == 'bottom' ? id.substring(0, 2) : null),
    if (_all.length > 1) ToolOption('Of', l.optionViewOf),
  ];

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'Of') {
        _of = _all[(_all.indexOf(_of) + 1) % _all.length];
      } else {
        _direction = o.keyword;
      }
      return true;
    }
    return false;
  }

  @override
  void point(Point2 p) {
    place(() => doc.addPartView(host.session.sheet, _direction, p, assembly: _of));
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) => [PreviewMark(cursor)];
}

/// A view of all of the drawing or plan; its grips then choose the part of it that shows.
class DrawingViewTool extends _PlaceTool {
  DrawingViewTool(super.host);

  @override
  DraftToolKind get kind => DraftToolKind.drawingView;
  @override
  String get name => l.toolDrawingView;
  @override
  String get prompt => l.promptDrawingView;

  late int _floor = host.session.floor;
  late final List<FloorInfo> _floors = doc.floors;

  @override
  String? get info => _floors.length < 2 ? null : _floors.firstWhere((f) => f.id == _floor).name;
  @override
  List<ToolOption> get options => [if (_floors.length > 1) ToolOption('Floor', l.optionFloor)];

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      _floor = _floors[(_floors.indexWhere((f) => f.id == _floor) + 1) % _floors.length].id;
      return true;
    }
    return false;
  }

  @override
  void point(Point2 p) {
    place(() => doc.addDrawingView(host.session.sheet, p, floor: _floor));
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) => [PreviewMark(cursor)];
}

/// Picks the view of a part that a tool starts from, unless one is selected.
mixin _FromView on DraftTool {
  int from = 0;

  void takeSelected() {
    final id = host.session.selected;
    if (id != null && _isPartView(id)) from = id;
  }

  bool _isPartView(int id) => doc.entityType(id) == 'view' && doc.getString(id, 'kind') != 'model';

  @override
  bool get picksEntity => from == 0;

  @override
  void pickEntity(int id, Point2 at) {
    if (!_isPartView(id)) throw StateError(l.pickPartView);
    from = id;
  }
}

/// Views from the sides of another one, in line with it, until Enter.
class ProjectViewTool extends _PlaceTool with _FromView {
  ProjectViewTool(super.host) {
    takeSelected();
  }

  @override
  DraftToolKind get kind => DraftToolKind.projectView;
  @override
  String get name => l.toolProjectView;
  @override
  String get prompt => from == 0 ? l.promptProjectFrom : l.promptProjectTo;

  @override
  void point(Point2 p) => place(() => doc.projectView(from, p));

  @override
  List<Preview> preview(Point2 cursor) {
    if (from == 0 || !doc.exists(from)) return const [];
    final area = doc.viewArea(from), at = _middle(area);
    final off = cursor - at;
    // It lands in line with the other one.
    return [
      viewOutline(area),
      PreviewLine(at, off.x.abs() >= off.y.abs() ? Point2(cursor.x, at.y) : Point2(at.x, cursor.y)),
    ];
  }
}

/// The part cut along a line over one of its views.
class SectionViewTool extends _PlaceTool with _FromView {
  SectionViewTool(super.host) {
    takeSelected();
  }

  Point2? _a, _b;

  @override
  DraftToolKind get kind => DraftToolKind.sectionView;
  @override
  String get name => l.toolSectionView;
  @override
  String get prompt => from == 0
      ? l.promptSectionFrom
      : _a == null
      ? l.promptSectionStart
      : _b == null
      ? l.promptSectionEnd
      : l.promptSectionPlace;
  @override
  Point2? get lastPoint => _b == null ? _a : null;
  @override
  bool get snaps => _b == null;

  @override
  void point(Point2 p) {
    final a = _a, b = _b;
    if (a == null) {
      _a = p;
    } else if (b == null) {
      if (p == a) return;
      _b = p;
    } else {
      place(() => doc.sectionView(from, a, b, p));
      finish();
    }
  }

  @override
  List<Preview> preview(Point2 cursor) => switch ((_a, _b)) {
    (final a?, null) => [PreviewLine(a, cursor)],
    (final a?, final b?) => [PreviewLine(a, b, strong: true), PreviewLine((a + b) * 0.5, cursor)],
    _ => const [],
  };
}

/// The usual dimensions of a view of the part: its size and its holes.
class ViewDimensionsTool extends DraftTool with _FromView {
  ViewDimensionsTool(super.host) {
    takeSelected();
    if (from != 0) _make();
  }

  @override
  DraftToolKind get kind => DraftToolKind.viewDimensions;
  @override
  String get name => l.toolViewDimensions;
  @override
  String get prompt => l.promptViewDimensions;
  @override
  Point2? get lastPoint => null;

  @override
  void pickEntity(int id, Point2 at) {
    super.pickEntity(id, at);
    _make();
  }

  void _make() {
    final view = from;
    from = 0; // another one, if this can't have any
    host.session.edit(name, () {
      if (doc.autoDimensions(view) == 0) throw StateError(l.viewDimensionsNone);
    });
    finish();
  }

  @override
  void point(Point2 p) {}

  @override
  List<Preview> preview(Point2 cursor) => const [];
}
