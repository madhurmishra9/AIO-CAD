// SPDX-License-Identifier: GPL-3.0-or-later
// Furnish tools (M3): place library items and your own blocks, and make a block from a
// selection. Library items go against the wall under the cursor, back to its face.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../draft/tools.dart';
import '../model/session.dart' show planTypes;

/// What the library sheet returns: an item from the library, or one of the document's blocks.
final class LibraryPick {
  const LibraryPick.item(Library this.library, LibraryItem this.item) : block = 0;
  const LibraryPick.block(this.block) : library = null, item = null;
  final Library? library;
  final LibraryItem? item;
  final int block;
}

/// The document's own blocks a user can place, linked drawings too: named, not from the library, not
/// inside a linked drawing, not paper space or another program's anonymous block (`*U12`, `*D3`, `*Paper_Space`).
List<int> userBlocks(AiocadDocument doc) => [
  for (final id in doc.list('block'))
    if (!doc.entityName(id).startsWith('*') && !doc.getString(id, 'source').startsWith(RegExp('library:|linked:'))) id,
];

/// The lines, polylines, circles and arcs of a block, as polylines (for previews).
List<List<Point2>> blockOutlines(AiocadDocument doc, int block) {
  final out = <List<Point2>>[];
  for (final t in const ['line', 'polyline', 'circle', 'arc']) {
    for (final id in doc.listIn(t, block)) {
      switch (t) {
        case 'line':
          out.add([doc.getPoint(id, 'start'), doc.getPoint(id, 'end')]);
        case 'polyline':
          final v = doc.getPoints(id, 'vertices');
          out.add(_bulged(v, doc.getBool(id, 'closed')));
        case 'circle':
          out.addAll(LibraryCircle(doc.getPoint(id, 'centre'), doc.getNumber(id, 'radius')).outline());
        case 'arc':
          out.addAll(
            LibraryArc(
              doc.getPoint(id, 'centre'),
              doc.getNumber(id, 'radius'),
              doc.getNumber(id, 'start_angle'),
              doc.getNumber(id, 'end_angle'),
            ).outline(),
          );
      }
    }
  }
  return out;
}

/// A polyline with its bulges as chords.
List<Point2> _bulged(List<PointW> v, bool closed) {
  final out = <Point2>[];
  final n = v.length;
  for (var i = 0; i < n; i++) {
    final a = v[i];
    out.add(Point2(a.x, a.y));
    if (i == n - 1 && !closed) break;
    final b = v[(i + 1) % n];
    if (a.w == 0) continue;
    // The arc through a and b with included angle 4·atan(bulge).
    final theta = 4 * math.atan(a.w);
    final dx = b.x - a.x, dy = b.y - a.y;
    final chord = math.sqrt(dx * dx + dy * dy);
    if (chord == 0) continue;
    final r = chord / (2 * math.sin(theta / 2));
    final mx = (a.x + b.x) / 2, my = (a.y + b.y) / 2;
    final h = r * math.cos(theta / 2);
    final cx = mx - dy / chord * h, cy = my + dx / chord * h;
    final a0 = math.atan2(a.y - cy, a.x - cx);
    final steps = math.max(2, (theta.abs() / (math.pi / 12)).ceil());
    for (var k = 1; k < steps; k++) {
      final t = a0 + theta * k / steps;
      out.add(Point2(cx + r.abs() * math.cos(t), cy + r.abs() * math.sin(t)));
    }
  }
  if (closed && out.isNotEmpty) out.add(out.first);
  return out;
}

/// Where an item placed against a wall goes: on the face nearest the cursor, its back on the
/// face and its depth into the room, facing away from the wall.
({Point2 at, double rotation})? wallPlacement(List<WallInfo> walls, Point2 cursor, double reach) {
  ({Point2 at, double rotation})? best;
  var bestGap = double.infinity;
  for (final w in walls) {
    if (w.length == 0) continue;
    final d = cursor - w.a;
    final along = d.x * w.u.x + d.y * w.u.y;
    if (along < 0 || along > w.length) continue;
    final across = d.x * w.n.x + d.y * w.n.y;
    final (left, right) = w.faces;
    // The face on the cursor's side, and the direction into the room from it.
    final onLeft = across >= w.middle;
    final face = onLeft ? left : right;
    final gap = onLeft ? across - face : face - across;
    if (gap < 0 || gap > reach || gap >= bestGap) continue;
    final inward = onLeft ? w.n : Point2(-w.n.x, -w.n.y);
    bestGap = gap;
    best = (at: w.at(along, face), rotation: math.atan2(inward.y, inward.x) * 180 / math.pi - 90);
  }
  return best;
}

/// Waits for a pick from the library sheet; the controller then starts [PlaceItemTool].
class PickItemTool extends DraftTool {
  PickItemTool(super.host, {required this.symbols}) : picked = host.pickLibraryItem(symbols: symbols);

  final bool symbols;
  final Future<LibraryPick?> picked;

  @override
  DraftToolKind get kind => symbols ? DraftToolKind.symbols : DraftToolKind.library;
  @override
  String get name => symbols ? l.toolSymbols : l.toolLibrary;
  @override
  String get prompt => l.promptPickItem;
  @override
  Point2? get lastPoint => null;
  @override
  void point(Point2 p) {}
  @override
  List<Preview> preview(Point2 cursor) => const [];
}

/// Places a library item or a block, once per click, until Esc. *Rotate* turns it 90°, *Flip*
/// mirrors it; library items that go against a wall turn to face the room from the wall under
/// the cursor.
class PlaceItemTool extends DraftTool {
  PlaceItemTool(super.host, this.pick)
    : _outlines =
          pick.item?.shapes.expand((s) => s.outline()).toList() ?? blockOutlines(host.session.document, pick.block),
      _base = pick.item != null ? Point2.zero : host.session.document.getPoint(pick.block, 'base');

  final LibraryPick pick;
  final List<List<Point2>> _outlines;
  final Point2 _base;
  double _rotation = 0;
  bool _flipped = false;
  int _placed = 0;

  bool get _againstWall => pick.item?.againstWall ?? false;

  @override
  DraftToolKind get kind => DraftToolKind.place;
  @override
  String get name => pick.item?.name ?? doc.entityName(pick.block);
  @override
  String get prompt => _againstWall ? l.promptPlaceAgainstWall : l.promptPlace;
  @override
  List<ToolOption> get options => [ToolOption('Rotate', l.optionRotate), ToolOption('Flip', l.optionFlip)];
  @override
  Point2? get lastPoint => null;
  @override
  bool get snaps => !_againstWall;
  @override
  ExprExpect get valueExpect => ExprExpect.angle;

  ({Point2 at, double rotation}) _placement(Point2 cursor) {
    final item = pick.item;
    if (item != null && item.againstWall) {
      final w = wallPlacement(wallsOf(doc, host.session.floor), cursor, math.max(item.depth, host.pixelSize * 24));
      if (w != null) return (at: w.at, rotation: w.rotation + _rotation);
    }
    return (at: cursor, rotation: _rotation);
  }

  @override
  void point(Point2 p) {
    final place = _placement(p);
    create('insert', (id) {
      final item = pick.item;
      if (item != null) {
        final layer = ensureItemLayer(doc, pick.library!, item);
        doc.setRef(id, 'block', EntityRef(ensureLibraryBlock(doc, item, layer)));
        doc.setRef(id, 'layer', EntityRef(layer));
      } else {
        doc.setRef(id, 'block', EntityRef(pick.block));
      }
      doc.setPoint(id, 'position', place.at);
      doc.setNumber(id, 'rotation', place.rotation % 360);
      if (_flipped) doc.setNumber(id, 'scale_x', -1);
    });
    ++_placed;
  }

  /// A typed number is the rotation in degrees.
  @override
  void value(double v, Point2 cursor) => _rotation = v;

  @override
  bool option(String text) {
    for (final o in options) {
      if (!o.matches(text)) continue;
      if (o.keyword == 'Rotate') _rotation = (_rotation + 90) % 360;
      if (o.keyword == 'Flip') _flipped = !_flipped;
      return true;
    }
    return false;
  }

  @override
  String? get info => _placed == 0 ? null : l.placedCount(_placed);

  @override
  List<Preview> preview(Point2 cursor) {
    final place = _placement(cursor);
    final a = place.rotation * math.pi / 180;
    final co = math.cos(a), si = math.sin(a);
    final sx = _flipped ? -1.0 : 1.0;
    Point2 map(Point2 q) {
      final x = (q.x - _base.x) * sx, y = q.y - _base.y;
      return Point2(place.at.x + co * x - si * y, place.at.y + si * x + co * y);
    }

    return [
      for (final o in _outlines) PreviewPolyline([for (final q in o) map(q)]),
    ];
  }
}

/// Make block: select objects, pick a base point, name it. The objects move into the block and
/// an insert of it takes their place, in one undo step.
class MakeBlockTool extends SelectionTool {
  MakeBlockTool(super.host);

  bool _asking = false;

  /// Completes when the block has been made or the dialog cancelled (tests await it).
  Future<void>? pending;

  @override
  DraftToolKind get kind => DraftToolKind.makeBlock;
  @override
  String get name => l.toolMakeBlock;
  @override
  String get prompt => selecting ? selectPrompt : l.promptBlockBase;
  @override
  Point2? get lastPoint => null;

  @override
  void selected() {
    for (final id in objects) {
      final t = doc.entityType(id);
      if (planTypes.contains(t)) throw StateError(l.blockNoPlanObjects);
    }
  }

  /// Constraints and driving dimensions on [ids]: objects in a block can't have them.
  int _rulesOn(Set<int> ids) {
    bool on(int rule) => doc.getAnchors(rule, 'anchors').any((a) => ids.contains(a.id));
    return doc.list('constraint').where(on).length +
        doc.list('dimension').where((id) => doc.getBool(id, 'driving') && on(id)).length;
  }

  @override
  void point(Point2 p) {
    if (selecting || _asking) return;
    final ids = objects;
    if (ids.isEmpty) return finish();
    selected();
    _asking = true;
    final used = {for (final id in doc.list('block')) doc.entityName(id)};
    var n = 1;
    while (used.contains(l.blockDefaultName(n))) {
      n++;
    }
    pending = runAsync(() async {
      final name = await host.askName(l.blockNameTitle, l.blockDefaultName(n));
      _asking = false;
      if (name == null) return;
      if (name.startsWith('*')) throw StateError(l.blockNameStar);
      if (used.contains(name)) throw StateError(l.blockNameTaken(name));
      final lost = _rulesOn(ids.toSet());
      if (lost > 0 && !await host.confirmLostRules(lost)) return;
      final insert = host.session.edit(name, () {
        final block = doc.createEntity('block', name: name);
        final moved = doc.transform(ids, Affine2.translate(Point2(-p.x, -p.y)));
        for (final id in moved) {
          doc.setRef(id, 'owner', EntityRef(block));
        }
        final insert = doc.createEntity('insert');
        doc.setRef(insert, 'block', EntityRef(block));
        doc.setPoint(insert, 'position', p);
        return insert;
      });
      host.session.selection = [insert];
      finish();
    });
  }

  @override
  List<Preview> preview(Point2 cursor) => const [];
}
