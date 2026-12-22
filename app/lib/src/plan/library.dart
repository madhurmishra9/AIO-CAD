// SPDX-License-Identifier: GPL-3.0-or-later
// The furniture and symbol library (M3): AIO-CAD's own drawings in assets/library/library.json.
// Placing an item makes a block (source "library:<id>") on first use and inserts it.
import 'dart:convert';
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart' show rootBundle;

/// One drawn shape of a library item, in the item's frame (mm).
sealed class LibraryShape {
  const LibraryShape();

  /// The shape as polylines (for previews and thumbnails); arcs and circles as chords.
  List<List<Point2>> outline();
}

final class LibraryLine extends LibraryShape {
  const LibraryLine(this.a, this.b);
  final Point2 a, b;
  @override
  List<List<Point2>> outline() => [
    [a, b],
  ];
}

/// A polyline; `w` of each vertex is the bulge to the next.
final class LibraryPolyline extends LibraryShape {
  const LibraryPolyline(this.vertices, {required this.closed});
  final List<PointW> vertices;
  final bool closed;
  @override
  List<List<Point2>> outline() => [
    [
      for (final v in vertices) Point2(v.x, v.y),
      if (closed && vertices.isNotEmpty) Point2(vertices.first.x, vertices.first.y),
    ],
  ];
}

final class LibraryCircle extends LibraryShape {
  const LibraryCircle(this.centre, this.radius);
  final Point2 centre;
  final double radius;
  @override
  List<List<Point2>> outline() => [_arc(centre, radius, 0, 360)];
}

/// An arc anticlockwise from [start] to [end] (degrees).
final class LibraryArc extends LibraryShape {
  const LibraryArc(this.centre, this.radius, this.start, this.end);
  final Point2 centre;
  final double radius, start, end;
  @override
  List<List<Point2>> outline() => [_arc(centre, radius, start, end)];
}

List<Point2> _arc(Point2 c, double r, double a0, double a1) {
  var sweep = a1 - a0;
  while (sweep <= 0) {
    sweep += 360;
  }
  final n = math.max(4, (sweep / 15).ceil());
  return [
    for (var i = 0; i <= n; i++)
      Point2(
        c.x + r * math.cos((a0 + sweep * i / n) * math.pi / 180),
        c.y + r * math.sin((a0 + sweep * i / n) * math.pi / 180),
      ),
  ];
}

/// A library item. Its back edge runs along x through the origin; it extends into +y.
final class LibraryItem {
  const LibraryItem({
    required this.id,
    required this.name,
    required this.category,
    required this.layer,
    required this.width,
    required this.depth,
    required this.height,
    required this.againstWall,
    required this.keywords,
    required this.shapes,
  });

  final String id, name, category, layer, keywords;
  final double width, depth, height;

  /// Whether it goes against a wall (a bed, a socket) rather than free-standing (a table).
  final bool againstWall;
  final List<LibraryShape> shapes;

  String get source => 'library:$id';
  bool get isSymbol => symbolCategories.contains(category);

  bool matches(String query) {
    final q = query.trim().toLowerCase();
    if (q.isEmpty) return true;
    return '$name $category $keywords'.toLowerCase().contains(q);
  }
}

/// Categories shown under Symbols; the rest are furniture.
const symbolCategories = {'Plumbing', 'Electrical'};

final class Library {
  const Library(this.items, this.layerColours);

  final List<LibraryItem> items;

  /// The colour of each layer the items use (created on first use).
  final Map<String, RgbaColour> layerColours;

  static Library? _loaded;

  /// The bundled library, loaded once.
  static Future<Library> load() async =>
      _loaded ??= Library.parse(await rootBundle.loadString('assets/library/library.json'));

  LibraryItem? byId(String id) {
    for (final i in items) {
      if (i.id == id) return i;
    }
    return null;
  }

  List<String> get categories =>
      [for (final i in items) i.category].fold(<String>[], (out, c) => out.contains(c) ? out : (out..add(c)));

  factory Library.parse(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    if (j['format'] != 'aiocad-library') throw const FormatException('not an AIO-CAD library');
    double n(Object? v) => (v as num).toDouble();
    LibraryShape shape(List<dynamic> s) {
      final v = [for (final x in s.skip(1)) n(x)];
      return switch (s.first as String) {
        'line' => LibraryLine(Point2(v[0], v[1]), Point2(v[2], v[3])),
        'rect' => LibraryPolyline([
          PointW(v[0], v[1], 0),
          PointW(v[2], v[1], 0),
          PointW(v[2], v[3], 0),
          PointW(v[0], v[3], 0),
        ], closed: true),
        'rrect' => _roundedRect(v[0], v[1], v[2], v[3], v[4]),
        'circle' => LibraryCircle(Point2(v[0], v[1]), v[2]),
        'arc' => LibraryArc(Point2(v[0], v[1]), v[2], v[3], v[4]),
        'poly' => LibraryPolyline([
          for (var i = 1; i + 1 < v.length; i += 2) PointW(v[i], v[i + 1], 0),
        ], closed: v[0] != 0),
        final t => throw FormatException('unknown library shape "$t"'),
      };
    }

    return Library(
      [
        for (final i in j['items'] as List)
          LibraryItem(
            id: i['id'] as String,
            name: i['name'] as String,
            category: i['category'] as String,
            layer: i['layer'] as String,
            width: n(i['width']),
            depth: n(i['depth']),
            height: n(i['height']),
            againstWall: i['wall'] as bool? ?? true,
            keywords: i['keywords'] as String? ?? '',
            shapes: [for (final s in i['shapes'] as List) shape(s as List)],
          ),
      ],
      {
        for (final MapEntry(:key, :value) in (j['layers'] as Map<String, dynamic>).entries)
          key: RgbaColour(int.parse(value as String, radix: 16)),
      },
    );
  }
}

/// A rectangle with corners rounded to r: arcs as polyline bulges (tan 22.5° for a quarter).
LibraryPolyline _roundedRect(double x0, double y0, double x1, double y1, double r) {
  r = math.min(r, math.min((x1 - x0).abs(), (y1 - y0).abs()) / 2);
  final b = math.tan(math.pi / 8);
  return LibraryPolyline([
    PointW(x0 + r, y0, 0),
    PointW(x1 - r, y0, b),
    PointW(x1, y0 + r, 0),
    PointW(x1, y1 - r, b),
    PointW(x1 - r, y1, 0),
    PointW(x0 + r, y1, b),
    PointW(x0, y1 - r, 0),
    PointW(x0, y0 + r, b),
  ], closed: true);
}

/// The layer named [name], created with [colour] if missing. Call inside an edit, once: the
/// document lists only committed entities, so a layer made earlier in the same edit isn't found.
int ensureLayer(AiocadDocument doc, String name, RgbaColour colour) {
  for (final id in doc.list('layer')) {
    if (doc.entityName(id) == name) return id;
  }
  final id = doc.createEntity('layer', name: name);
  doc.setColour(id, 'colour', colour);
  return id;
}

/// The item's layer, created on first use. Call inside an edit, once (see [ensureLayer]).
int ensureItemLayer(AiocadDocument doc, Library library, LibraryItem item) =>
    ensureLayer(doc, item.layer, library.layerColours[item.layer] ?? const RgbaColour(0x808080FF));

/// The document's block for [item], made from the library on first use with its shapes on
/// [layer]. Call inside an edit.
int ensureLibraryBlock(AiocadDocument doc, LibraryItem item, int layer) {
  for (final id in doc.list('block')) {
    if (doc.getString(id, 'source') == item.source) return id;
  }
  final used = {for (final id in doc.list('block')) doc.entityName(id)};
  var name = item.name;
  for (var n = 2; used.contains(name); n++) {
    name = '${item.name} $n';
  }
  final block = doc.createEntity('block', name: name);
  doc.setString(block, 'source', item.source);
  doc.setNumber(block, 'height', item.height); // the 3D preview's height
  for (final s in item.shapes) {
    final int id;
    switch (s) {
      case LibraryLine(:final a, :final b):
        id = doc.createEntity('line');
        doc.setPoint(id, 'start', a);
        doc.setPoint(id, 'end', b);
      case LibraryPolyline(:final vertices, :final closed):
        id = doc.createEntity('polyline');
        doc.setPoints(id, 'vertices', vertices);
        doc.setBool(id, 'closed', closed);
      case LibraryCircle(:final centre, :final radius):
        id = doc.createEntity('circle');
        doc.setPoint(id, 'centre', centre);
        doc.setNumber(id, 'radius', radius);
      case LibraryArc(:final centre, :final radius, :final start, :final end):
        id = doc.createEntity('arc');
        doc.setPoint(id, 'centre', centre);
        doc.setNumber(id, 'radius', radius);
        doc.setNumber(id, 'start_angle', start);
        doc.setNumber(id, 'end_angle', end);
    }
    doc.setRef(id, 'owner', EntityRef(block));
    doc.setRef(id, 'layer', EntityRef(layer));
  }
  return block;
}

/// The library item a block was made from, if any.
LibraryItem? libraryItemOf(AiocadDocument doc, Library library, int block) {
  final source = doc.getString(block, 'source');
  return source.startsWith('library:') ? library.byId(source.substring(8)) : null;
}
