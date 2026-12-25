// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing sheets through dart:ffi. Needs a built core:
//   AIOCAD_CORE_LIB=$PWD/../../../build/core/libaiocad_core.so flutter test test/sheet_ffi_test.dart
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  final libPath = Platform.environment['AIOCAD_CORE_LIB'];
  final skip = libPath == null ? 'AIOCAD_CORE_LIB not set' : false;

  group('sheets via FFI', () {
    late AiocadCore core;
    setUpAll(() => core = AiocadCore.openAt(libPath!));

    test('views, a title block, copies', () async {
      final doc = AiocadDocument.create(core);
      addTearDown(doc.dispose);
      doc.edit('Box', () => doc.addBox(width: 120, depth: 80, height: 40));
      while (doc.partBusy) {
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
      final sheet = doc.edit('New sheet', () => doc.addSheet(name: 'Lid', content: 'part'));
      expect(doc.undoLabel, 'New sheet');
      final views = doc.listIn('view', sheet);
      expect(views, hasLength(4));
      final area = doc.viewArea(views.first);
      expect(area.max.x - area.min.x, closeTo(120, 1e-4));

      final info = doc.sheetsInfo;
      expect(info.sheets.single.name, 'Lid');
      expect(info[sheet]!.texts['scale'], '1:1');
      expect((info[sheet]!.width, info[sheet]!.height), (420, 297));
      expect(info.papers, containsAll(['A4', 'Letter']));
      final title = info[sheet]!.title;
      doc.edit('Fill in', () => doc.setBlockField(title, 'NUMBER', 'A-100'));
      expect(doc.blockFields(title).firstWhere((f) => f.tag == 'NUMBER').text, 'A-100');
      doc.edit('Empty', () => doc.setBlockField(title, 'NUMBER', ''));
      expect(doc.getStrings(title, 'fields'), isEmpty);

      final right = doc.edit('Project', () => doc.projectView(views.first, Point2(area.max.x + 60, area.min.y)));
      expect(doc.getString(right, 'align'), 'horizontal');
      final mid = (area.min + area.max) * 0.5;
      final cut = doc.edit('Cut',
          () => doc.sectionView(views.first, Point2(mid.x, area.min.y), Point2(mid.x, area.max.y), Point2(300, mid.y)));
      expect(doc.getString(cut, 'letter'), 'A');
      final copy = doc.edit('Copy', () => doc.copySheet(sheet));
      expect(doc.listIn('view', copy), hasLength(6));
      doc.edit('Order', () => doc.moveSheet(copy, before: sheet));
      expect([for (final s in doc.sheetsInfo.sheets) s.id], [copy, sheet]);
      doc.edit('Paper', () => doc.setPaper(sheet, 'A4', landscape: false));
      expect(doc.sheetsInfo[sheet]!.width, 210);
      doc.edit('Delete', () => doc.removeEntity(sheet));
      expect(doc.sheetsInfo.sheets.single.id, copy);
      expect(() => doc.addPartView(copy, 'sideways', const Point2(0, 0)), throwsA(isA<AiocadCoreException>()));
    });
  }, skip: skip);
}
