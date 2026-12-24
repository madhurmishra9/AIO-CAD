// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing sheets (M6, ADR-022): making them and the views on them. Places are in mm of paper from
// the lower left corner. Inside [AiocadDocument.edit] these belong to its transaction.
import 'dart:convert';
import 'dart:ffi';

import 'package:ffi/ffi.dart';

import 'document.dart';

/// Entity types that are only on sheets.
const sheetTypes = ['view', 'leader', 'centre_mark', 'table'];

final class SheetInfo {
  const SheetInfo({
    required this.id,
    required this.name,
    required this.width,
    required this.height,
    required this.frameMin,
    required this.frameMax,
    required this.title,
    required this.texts,
  });

  factory SheetInfo._(Map<String, dynamic> j) {
    final f = (j['frame'] as List).cast<num>();
    return SheetInfo(
      id: j['id'] as int,
      name: j['name'] as String,
      width: (j['width'] as num).toDouble(),
      height: (j['height'] as num).toDouble(),
      frameMin: Point2(f[0].toDouble(), f[1].toDouble()),
      frameMax: Point2(f[2].toDouble(), f[3].toDouble()),
      title: j['title'] as int,
      texts: (j['texts'] as Map).cast<String, String>(),
    );
  }

  final int id;
  final String name;

  /// Of the paper, mm, as it lies.
  final double width, height;
  final Point2 frameMin, frameMax;

  /// The insert of its title block, or 0.
  final int title;

  /// What the automatic texts stand for on it, by name: `scale` for `{scale}`, `number`...
  final Map<String, String> texts;
}

/// The sheets in their order, and what there is to choose from.
final class SheetsInfo {
  const SheetsInfo(this.sheets, {required this.titleBlocks, required this.papers, required this.scales});

  final List<SheetInfo> sheets;
  final List<String> titleBlocks, papers;

  /// Scales drawings are made at, as 1:scale, the largest picture first.
  final List<double> scales;

  SheetInfo? operator [](int id) {
    for (final s in sheets) {
      if (s.id == id) return s;
    }
    return null;
  }
}

/// Something to fill in on an insert of a block, as a title block.
final class BlockField {
  const BlockField({required this.tag, required this.prompt, required this.standard, required this.text});

  final String tag;
  final String prompt;

  /// What stands there until something is filled in.
  final String standard;
  final String text;
}

extension DocumentSheets on AiocadDocument {
  SheetsInfo get sheetsInfo {
    final j = jsonDecode(core.readString((b, c, l) => core.raw.ac_sheet_info(handle, b, c, l))) as Map<String, dynamic>;
    return SheetsInfo(
      [for (final s in j['sheets'] as List) SheetInfo._(s as Map<String, dynamic>)],
      titleBlocks: (j['title_blocks'] as List).cast<String>(),
      papers: (j['papers'] as List).cast<String>(),
      scales: [for (final s in j['scales'] as List) (s as num).toDouble()],
    );
  }

  int _made(int Function(Pointer<Uint64> out, Arena arena) make) => using((arena) {
        final out = arena<Uint64>();
        core.check(make(out, arena));
        return out.value;
      });

  /// A new sheet behind the others. [title]: one of [SheetsInfo.titleBlocks], `#<id>` for any block,
  /// or '' for none. [content]: `part` (the usual views of the solids), `model` (all of the drawing
  /// or plan) or ''. [scale] 0: the largest standard one that fits.
  int addSheet({
    String name = '',
    String paper = 'A3',
    bool landscape = true,
    String projection = 'first',
    String title = 'iso-large',
    String content = '',
    double scale = 0,
  }) =>
      _made((out, arena) {
        final options = jsonEncode({
          'name': name,
          'paper': paper,
          'landscape': landscape,
          'projection': projection,
          'title': title,
          'content': content,
          'scale': scale,
        });
        return core.raw.ac_sheet_add(handle, options.toNativeUtf8(allocator: arena).cast(), out);
      });

  /// A view of the part with its middle at [at]: `front`, `back`, `left`, `right`, `top`, `bottom` or
  /// `iso`. [scale] 0: that of the sheet's other views, or one that fits.
  int addPartView(int sheet, String direction, Point2 at, {double scale = 0}) => _made((out, arena) =>
      core.raw.ac_sheet_add_view(handle, sheet, direction.toNativeUtf8(allocator: arena).cast(), at.x, at.y, scale, out));

  /// A view of the drawing or plan, of all of it unless a window is given.
  int addDrawingView(int sheet, Point2 at, {Point2? min, Point2? max, double scale = 0}) =>
      _made((out, _) => core.raw.ac_sheet_add_drawing_view(
          handle, sheet, min?.x ?? 0, min?.y ?? 0, max?.x ?? 0, max?.y ?? 0, at.x, at.y, scale, out));

  /// The part from the side of [view] that [at] lies on, in line with it.
  int projectView(int view, Point2 at) =>
      _made((out, _) => core.raw.ac_sheet_project_view(handle, view, at.x, at.y, out));

  /// The part cut along the line from [a] to [b] over [view].
  int sectionView(int view, Point2 a, Point2 b, Point2 at) =>
      _made((out, _) => core.raw.ac_sheet_section_view(handle, view, a.x, a.y, b.x, b.y, at.x, at.y, out));

  /// What a view takes up of its sheet.
  ({Point2 min, Point2 max}) viewArea(int view) => using((arena) {
        final a = arena<Double>(4);
        core.check(core.raw.ac_sheet_view_area(handle, view, a));
        return (min: Point2(a[0], a[1]), max: Point2(a[2], a[3]));
      });

  /// Another title block, as in [addSheet]; fields of the same name keep their text.
  void setTitleBlock(int sheet, String title) => using((arena) =>
      core.check(core.raw.ac_sheet_set_title_block(handle, sheet, title.toNativeUtf8(allocator: arena).cast())));

  /// Another paper size; the title block stays in its corner.
  void setPaper(int sheet, String paper, {required bool landscape}) => using((arena) => core.check(
      core.raw.ac_sheet_set_paper(handle, sheet, paper.toNativeUtf8(allocator: arena).cast(), landscape ? 1 : 0)));

  /// A sheet with everything on it, behind the original.
  int copySheet(int sheet) => _made((out, _) => core.raw.ac_sheet_copy(handle, sheet, out));

  /// Moves a sheet before another one, or to the end (0).
  void moveSheet(int sheet, {int before = 0}) => core.check(core.raw.ac_sheet_move(handle, sheet, before));

  /// What can be filled in on an insert.
  List<BlockField> blockFields(int insert) => [
        for (final f
            in jsonDecode(core.readString((b, c, l) => core.raw.ac_sheet_fields(handle, insert, b, c, l))) as List)
          BlockField(
              tag: f['tag'] as String,
              prompt: f['prompt'] as String,
              standard: f['default'] as String,
              text: f['text'] as String),
      ];

  /// Fills in one field; its standard text empties it.
  void setBlockField(int insert, String tag, String text) {
    final before = getStrings(insert, 'fields');
    final standard = blockFields(insert).firstWhere((f) => f.tag == tag).standard;
    setStrings(insert, 'fields', [
      for (var i = 0; i + 1 < before.length; i += 2)
        if (before[i] != tag) ...[before[i], before[i + 1]],
      if (text != standard) ...[tag, text],
    ]);
  }
}
