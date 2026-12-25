// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures in a drawing (M6b): a scanned plan or a photo to trace, a logo on a sheet. They are
// placed by two corners, then scaled by a distance that is known.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'tools.dart';

/// A picture's file, as picked.
typedef PickedPicture = ({String name, Uint8List bytes});

/// The corners of picture [id], anticlockwise from its lower left one.
List<Point2> pictureCorners(AiocadDocument doc, int id) {
  final at = doc.getPoint(id, 'position');
  final t = doc.getNumber(id, 'rotation') * math.pi / 180;
  final w = doc.getNumber(id, 'width'), h = doc.getNumber(id, 'height');
  final along = Point2(w * math.cos(t), w * math.sin(t)), up = Point2(-h * math.sin(t), h * math.cos(t));
  return [at, at + along, at + along + up, at + up];
}

/// The single selected picture, or 0.
int _selectedPicture(ToolHost host) {
  final sel = host.session.selection;
  return sel.length == 1 && host.session.document.entityType(sel.single) == 'image' ? sel.single : 0;
}

/// Asks for a file, then for where its picture goes: a corner, and the opposite one or its width.
/// Then [PictureScaleTool]. With [replace], the selected picture shows the new file instead.
class PictureTool extends DraftTool {
  PictureTool(super.host, {this.replace = false}) : _old = replace ? _selectedPicture(host) : 0 {
    if (replace && _old == 0) throw StateError(l.pictureSelect);
    // Once the controller listens.
    Future.microtask(() => runAsync(_pick));
  }

  final bool replace;
  final int _old;
  AddedPicture? _picture;
  String _name = '';
  Point2? _corner;

  Future<void> _pick() async {
    final picked = await host.pickPicture();
    if (done) return;
    if (picked == null) return finish();
    final AddedPicture p;
    try {
      p = doc.addPicture(picked.bytes);
    } on AiocadCoreException {
      finish();
      rethrow;
    }
    if (replace) {
      if (doc.exists(_old)) {
        host.session.edit(l.pictureReplace, () {
          doc.setString(_old, 'media', p.id);
          doc.setNumber(_old, 'height', doc.getNumber(_old, 'width') * p.height / p.width);
        });
      }
      return finish();
    }
    _picture = p;
    _name = picked.name;
  }

  @override
  DraftToolKind get kind => replace ? DraftToolKind.pictureReplace : DraftToolKind.picture;
  @override
  String get name => replace ? l.pictureReplace : l.toolPicture;
  @override
  String get prompt => _picture == null
      ? l.promptPictureFile
      : _corner == null
      ? l.promptPictureCorner
      : l.promptPictureOpposite;
  @override
  Point2? get lastPoint => _corner;

  /// How wide it is with its opposite corner at [p]: it keeps its proportions.
  double _width(Point2 p) {
    final d = p - _corner!;
    return math.max(d.x.abs(), d.y.abs() * _picture!.width / _picture!.height);
  }

  /// Its lower left corner: the first one may be any of the four.
  Point2 _lowerLeft(Point2 p, double w) {
    final c = _corner!, h = w * _picture!.height / _picture!.width;
    return Point2(p.x < c.x ? c.x - w : c.x, p.y < c.y ? c.y - h : c.y);
  }

  void _place(Point2 at, double w) {
    if (!(w > 0)) throw StateError(l.pictureNeedsWidth);
    final p = _picture!;
    final id = create('image', (id) {
      doc
        ..setString(id, 'media', p.id)
        ..setPoint(id, 'position', at)
        ..setNumber(id, 'width', w)
        ..setNumber(id, 'height', w * p.height / p.width);
      if (host.session.sheet == 0) {
        // Its own layer, to hide or lock what is traced; and it fades behind the drawing.
        doc.setRef(id, 'layer', EntityRef(ensureLayer(doc, l.layerPictures, const RgbaColour(0x808080FF))));
      } else {
        doc.setNumber(id, 'opacity', 1);
      }
      if (_name.isNotEmpty) doc.renameEntity(id, _name);
    });
    host.session.selection = [id];
    if (host.session.sheet == 0) next = PictureScaleTool(host);
    finish();
  }

  @override
  void point(Point2 p) {
    if (_picture == null) return;
    if (_corner == null) {
      _corner = p;
      return;
    }
    final w = _width(p);
    _place(_lowerLeft(p, w), w);
  }

  /// A typed number is its width.
  @override
  void value(double v, Point2 cursor) {
    if (_picture == null) return;
    if (_corner == null) throw StateError(prompt);
    _place(_corner!, v);
  }

  @override
  List<Preview> preview(Point2 cursor) {
    if (_picture == null || _corner == null) return const [];
    final w = _width(cursor), h = w * _picture!.height / _picture!.width, at = _lowerLeft(cursor, w);
    return [
      PreviewPolyline([at, Point2(at.x + w, at.y), Point2(at.x + w, at.y + h), Point2(at.x, at.y + h)], closed: true),
    ];
  }
}

/// Makes the selected picture true to scale: two points on it, and how far apart they really are.
class PictureScaleTool extends DraftTool {
  PictureScaleTool(super.host) : picture = _selectedPicture(host) {
    if (picture == 0) throw StateError(l.pictureSelect);
  }

  final int picture;
  Point2? _a, _b;

  @override
  DraftToolKind get kind => DraftToolKind.pictureScale;
  @override
  String get name => l.toolPictureScale;
  @override
  String get prompt => _a == null
      ? l.promptPictureScaleFirst
      : _b == null
      ? l.promptPictureScaleSecond
      : l.promptPictureScaleLength;
  @override
  Point2? get lastPoint => _b == null ? _a : null;

  // Its points are in the picture, where there is nothing to snap to or line up with.
  @override
  bool get snaps => false;
  @override
  bool get tracks => false;

  @override
  void point(Point2 p) {
    if (_a == null) {
      _a = p;
    } else if (_b == null) {
      if (p == _a) throw StateError(l.pictureTwoPoints);
      _b = p;
    }
  }

  @override
  void value(double v, Point2 cursor) {
    final a = _a, b = _b;
    if (a == null || b == null) throw StateError(prompt);
    if (!(v > 0)) throw StateError(l.pictureNeedsWidth);
    if (!doc.exists(picture)) return finish();
    final d = b - a;
    host.session.edit(name, () => doc.transform([picture], Affine2.scale(v / math.sqrt(d.x * d.x + d.y * d.y), a)));
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) => [
    if (_a case final a?) ...[PreviewMark(a), PreviewLine(a, _b ?? cursor)],
    if (_b case final b?) PreviewMark(b),
  ];
}
