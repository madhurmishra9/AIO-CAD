// SPDX-License-Identifier: GPL-3.0-or-later
// Document model and jobs through dart:ffi. Needs a built core:
//   AIOCAD_CORE_LIB=$PWD/../../../build/core/libaiocad_core.so flutter test test/document_ffi_test.dart
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';

void main() {
  final libPath = Platform.environment['AIOCAD_CORE_LIB'];
  final skip = libPath == null ? 'AIOCAD_CORE_LIB not set' : false;

  group('document via FFI', () {
    late AiocadCore core;
    late Directory tmp;
    setUpAll(() {
      core = AiocadCore.openAt(libPath!);
      tmp = Directory.systemTemp.createTempSync('aiocad_doc_test');
    });
    tearDownAll(() => tmp.deleteSync(recursive: true));

    test('edit, read back, undo and redo', () {
      final doc = AiocadDocument.create(core);
      expect(doc.list('layer'), [AC_ENTITY_DEFAULT_LAYER]);
      expect(doc.isDirty, isFalse);
      final box = doc.edit('Add box', () {
        final id = doc.createEntity('box');
        doc.setNumber(id, 'width', 55.5);
        doc.setValue(id, 'colour', const RgbaColour(0x336699FF));
        return id;
      });
      expect(doc.entityType(box), 'box');
      expect(doc.entityName(box), 'Box 1');
      expect(doc.getNumber(box, 'width'), 55.5);
      expect(doc.getValue(box, 'colour'), const RgbaColour(0x336699FF));
      expect(doc.getValue(box, 'layer'), const EntityRef(AC_ENTITY_DEFAULT_LAYER));
      expect(doc.kindOf(box, 'height'), ValueKind.number);
      expect(doc.isDirty, isTrue);
      expect(doc.undoLabel, 'Add box');
      doc.undo();
      expect(doc.exists(box), isFalse);
      expect(doc.redoLabel, 'Add box');
      doc.redo();
      expect(doc.getNumber(box, 'width'), 55.5);
      doc.dispose();
      expect(doc.isDisposed, isTrue);
      expect(() => doc.revision, throwsStateError);
    });

    test('invalid commits throw and change nothing; edit() aborts on error', () {
      final doc = AiocadDocument.create(core);
      final rev = doc.revision;
      expect(
        () => doc.edit('bad', () {
          final id = doc.createEntity('box');
          doc.setNumber(id, 'width', -1);
        }),
        throwsA(isA<AiocadCoreException>().having((e) => e.status, 'status', AC_ERR_INVALID_ARGUMENT)),
      );
      expect(doc.revision, rev);
      expect(doc.list('box'), isEmpty);
      expect(() => doc.edit('boom', () => throw StateError('x')), throwsStateError);
      expect(doc.list('box'), isEmpty);
      doc.begin('still usable');
      doc.renameEntity(AC_ENTITY_DEFAULT_LAYER, 'Walls');
      doc.commit();
      expect(doc.entityName(AC_ENTITY_DEFAULT_LAYER), 'Walls');
      expect(() => doc.getNumber(999, 'width'), throwsA(isA<AiocadCoreException>()));
      doc.dispose();
    });

    test('change stream and changedSince', () async {
      final doc = AiocadDocument.create(core);
      final revisions = <int>[];
      final sub = doc.changes.listen(revisions.add);
      final start = doc.revision;
      final box = doc.edit('a', () => doc.createEntity('box'));
      doc.edit('b', () => doc.setNumber(box, 'x', 5));
      doc.undo();
      await Future<void>.delayed(const Duration(milliseconds: 100));
      expect(revisions, [start + 1, start + 2, start + 3]);
      expect(doc.changedSince(start), [box]);
      await sub.cancel();
      doc.edit('c', () => doc.setNumber(box, 'y', 1));
      await Future<void>.delayed(const Duration(milliseconds: 50));
      expect(revisions.length, 3);
      doc.dispose();
    });

    test('save and load jobs', () async {
      final path = '${tmp.path}/plan.aiocad';
      final doc = AiocadDocument.create(core);
      final box = doc.edit('Add', () {
        final id = doc.createEntity('box', name: 'Crate ⌂');
        doc.setNumber(id, 'depth', 12.25);
        return id;
      });
      final save = doc.save(path);
      await save.result;
      expect(save.progress, 1.0);
      expect(doc.isDirty, isFalse);
      expect(File(path).existsSync(), isTrue);

      final loaded = await AiocadDocument.load(core, path).result;
      expect(loaded.entityName(box), 'Crate ⌂');
      expect(loaded.getNumber(box, 'depth'), 12.25);
      expect(loaded.isDirty, isFalse);
      loaded.dispose();

      doc.edit('Edit', () => doc.setNumber(box, 'depth', 3));
      final ser = await doc.serialize().result;
      expect(doc.isDirty, isTrue);
      doc.markSaved(ser.saveToken);
      expect(doc.isDirty, isFalse);
      final fromBytes = await AiocadDocument.loadBytes(core, ser.bytes).result;
      expect(fromBytes.getNumber(box, 'depth'), 3);
      fromBytes.dispose();
      doc.dispose();
    });

    test('job errors are exceptions with the engine message', () async {
      await expectLater(
        AiocadDocument.load(core, '${tmp.path}/missing.aiocad').result,
        throwsA(isA<AiocadCoreException>()
            .having((e) => e.status, 'status', AC_ERR_IO)
            .having((e) => e.message, 'message', contains("Can't open"))),
      );
      await expectLater(
        AiocadDocument.loadBytes(core, Uint8List.fromList([1, 2, 3])).result,
        throwsA(isA<AiocadCoreException>().having((e) => e.status, 'status', AC_ERR_FORMAT)),
      );
      final job = AiocadDocument.loadBytes(core, Uint8List(0));
      job.cancel();
      await expectLater(
        job.result,
        throwsA(isA<AiocadCoreException>()
            .having((e) => e.status, 'status', anyOf(AC_ERR_CANCELLED, AC_ERR_FORMAT))),
      );
      expect(core.fileSchemaVersion, 1);
    });
  }, skip: skip);
}
