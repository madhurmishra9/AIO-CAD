// SPDX-License-Identifier: GPL-3.0-or-later
// Assemblies in the shell (M7, ADR-024). As part_test.dart, it needs the engine and has no native
// viewport: what a tap would hit is handed to the editor.
import 'dart:io';

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aio_cad/src/part/assembly_ui.dart';
import 'package:aio_cad/src/part/part_controller.dart';
import 'package:aio_cad/src/services/file_dialogs.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'pumps.dart';
import 'support.dart';

void main() {
  final engineSkip = AiocadCore.instance == null;
  late Directory root;
  setUp(() => root = Directory.systemTemp.createTempSync('aiocad_assembly'));
  tearDown(() => root.deleteSync(recursive: true));

  /// The app with a document of two bodies: a box of 120 x 80 x 40 and a lid of 120 x 80 x 6.
  Future<DocumentSession> start(
    WidgetTester tester, {
    Size size = const Size(1280, 800),
    FakeFileDialogs? dialogs,
  }) async {
    tester.view.physicalSize = size;
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final services = await tester.runAsync(() => testServices(root: root, dialogs: dialogs));
    await tester.pumpWidget(AiocadApp(services: services!));
    final app = tester.state<AiocadAppState>(find.byType(AiocadApp));
    app.workspace.presentJob = <T>(job, label) => job.result;
    await tester.runAsync(app.workspace.refreshLists);
    await settle(tester);
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle(tester);
    final s = app.workspace.active!;
    final box = s.addBox('Box'), lid = s.addBox('Box');
    s
      ..setLength('Lid', boxPart(s.document, lid, 'height'), 'length', 6)
      ..rename('name', box, 'Case')
      ..rename('name', lid, 'Lid');
    await settleUntil(tester, () => !s.document.partBusy, 'the solids');
    return s;
  }

  Future<void> tap(WidgetTester tester, String key) async {
    final what = find.byKey(Key(key));
    await tester.ensureVisible(what);
    await tester.tap(what);
    await tabs(tester);
  }

  Future<void> assembly(WidgetTester tester, DocumentSession s) async {
    await tester.tap(find.text('Create'));
    await tabs(tester);
    expect(s.nameOf(s.assembly), 'Assembly 1');
    await tap(tester, 'addPart');
    await tap(tester, 'addPart-${s.bodies.first}');
    await tap(tester, 'more-${s.bodies.last}');
    await tap(tester, 'addPartsGo');
    await settleUntil(tester, () => !s.document.partBusy, 'the parts');
  }

  PartController partOf(WidgetTester tester) => tester.widget<MateBar>(find.byType(MateBar)).part;

  /// The top or bottom of a part, or a side of it (s0 to s3).
  ShapeRef face(DocumentSession s, int instance, String which) {
    final doc = s.document, body = doc.getRef(instance, 'body').id;
    final block = boxPart(doc, body, 'height');
    final outline = doc.listIn('polyline', doc.getRef(block, 'sketch').id).single;
    return ShapeRef(kind: 'face', of: instance, name: which.startsWith('s') && which.length == 2 ? '$block/$outline:$which' : '$block/$which');
  }

  Future<void> hit(WidgetTester tester, ShapeRef ref) async {
    partOf(tester).grab!([ShapeHit(ref, ref.of, (x: 0, y: 0, z: 0), 0)]);
    await settle(tester);
  }

  Future<void> type(WidgetTester tester, String key, String text) async {
    final field = find.descendant(of: find.byKey(Key(key)), matching: find.byType(TextField));
    await tester.ensureVisible(field);
    await tester.enterText(field, text);
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(tester);
  }

  String textOf(WidgetTester tester, String key) => tester.widget<Text>(find.byKey(Key(key))).data!;

  testWidgets('parts are added, mated, moved, fixed and hidden', (tester) async {
    final s = await start(tester);
    final doc = s.document;
    Future<void> solved() => settleUntil(tester, () => !doc.partBusy, 'the places');
    Point3 at(int instance) => Placement.of(doc.getNumbers(instance, 'place')).at;

    await tap(tester, 'newAssembly');
    await assembly(tester, s);
    expect(find.byKey(const Key('newSketch')), findsNothing);
    final [box, lid] = doc.listIn('instance', s.assembly);
    expect((s.nameOf(box), s.nameOf(lid)), ('Case', 'Lid'));
    expect((doc.getBool(box, 'fixed'), doc.getBool(lid, 'fixed')), (true, false));
    expect(at(lid).x, closeTo(120 + 12 - 150, 1e-6)); // the lid's body is at 150
    expect(s.selection, [box, lid]);
    expect(doc.undoLabel, 'Add part');

    // A mate, by its two faces; what doesn't fit says why.
    final part = partOf(tester);
    part.clear();
    final undone = doc.lastEdit;
    await tap(tester, 'addMate');
    expect(textOf(tester, 'matePrompt'), contains('first part'));
    // A tap beside the face's edge means the face, and what lies behind it is not meant.
    ShapeHit at0(ShapeRef r) => ShapeHit(r, r.of, (x: 0, y: 0, z: 0), 0);
    final beside = ShapeRef(kind: 'edge', of: box, name: ([face(s, box, 'end').name, face(s, box, 's0').name]..sort()).join('&'));
    expect(doc.describeShape(beside).type, 'line');
    part.grab!([at0(beside), at0(face(s, box, 'end')), at0(face(s, box, 'start'))]);
    await settle(tester);
    expect(textOf(tester, 'matePrompt'), contains('other part'));
    expect(part.marked, [face(s, box, 'end')]);
    final edge = ShapeRef(kind: 'edge', of: lid, name: ([face(s, lid, 'end').name, face(s, lid, 's0').name]..sort()).join('&'));
    await hit(tester, edge);
    expect(textOf(tester, 'mateMessage'), contains('two flat faces'));
    await hit(tester, face(s, lid, 'start'));
    final mate = part.assembly.mate;
    expect(mate, isNot(0));
    expect((doc.getString(mate, 'kind'), doc.getBool(mate, 'flip')), ('against', false));
    await solved();
    expect(at(lid).z, closeTo(40, 1e-6));
    await type(tester, 'prop-offset-$mate', '5');
    await solved();
    expect(at(lid).z, closeTo(45, 1e-6));
    await tap(tester, 'mate-level');
    await solved();
    expect(Placement.of(doc.getNumbers(lid, 'place')).turn.w.abs(), lessThan(1e-6)); // upside down now
    await tap(tester, 'mate-against');
    await type(tester, 'prop-offset-$mate', '0');
    await tap(tester, 'mateDone');
    await solved();
    expect(part.assembly.active, isFalse);
    expect((doc.lastEdit != undone, doc.undoLabel), (true, 'Mate'));
    s.undo(); // all of it was one step
    await solved();
    expect(doc.exists(mate), isFalse);
    expect(at(lid).z, 0);
    s.redo();
    await solved();
    expect(at(lid).z, closeTo(40, 1e-6));

    // Of two selected faces at once; cancelled, nothing is left of it.
    part.select([face(s, box, 's0'), face(s, lid, 's0')], [box, lid]);
    await settle(tester);
    await tap(tester, 'offerMate');
    await solved();
    expect(doc.getString(part.assembly.mate, 'kind'), 'level'); // they face the same way
    await tap(tester, 'mateCancel');
    await solved();
    expect(doc.listIn('mate', s.assembly), [mate]);

    // The list, and what goes wrong.
    await tester.tap(find.byKey(const Key('objectsTab')));
    await tabs(tester);
    expect(find.text('Case – Lid'), findsOneWidget);
    expect(find.text('Can move in 3 ways'), findsOneWidget);
    await tap(tester, 'mate-menu-$mate');
    await tap(tester, 'assembly-suppress');
    await solved();
    expect(textOf(tester, 'mate-message-$mate'), 'Face to face · Suppressed');
    s.undo();
    s.edit('against it', () {
      final other = doc.createEntity('mate');
      doc
        ..setRef(other, 'owner', EntityRef(s.assembly))
        ..setNumber(other, 'offset', 10)
        ..setShapes(other, 'shapes', [face(s, box, 'end'), face(s, lid, 'start')]);
    });
    await solved();
    final wrong = doc.listIn('mate', s.assembly).last;
    expect(textOf(tester, 'mate-message-$wrong'), "it can't hold together with the others");
    await tap(tester, 'mate-menu-$wrong');
    await tap(tester, 'assembly-delete');
    await tap(tester, 'visible-$lid');
    expect(doc.getBool(lid, 'visible'), isFalse);
    await tap(tester, 'visible-$lid');

    // Its place, by hand: along the mate it goes.
    await tap(tester, 'instance-$lid');
    await tester.tap(find.byKey(const Key('propertiesTab')));
    await tabs(tester);
    expect(textOf(tester, 'freedom-$lid'), 'Can move in 3 ways');
    await type(tester, 'prop-at-x-$lid', '-140');
    await solved();
    expect(at(lid).x, closeTo(-140, 1e-6));
    await type(tester, 'prop-turn-z-$lid', '90');
    await solved();
    expect(Placement.of(doc.getNumbers(lid, 'place')).angles.z, closeTo(90, 1e-6));
    expect(at(lid).z, closeTo(40, 1e-6));
    await tap(tester, 'prop-fixed-$lid');
    expect(textOf(tester, 'freedom-$lid'), 'Fixed');
    await settleUntil(tester, () => part.measurement != null, 'its sizes');
    expect(part.measurement!.volume, closeTo(120 * 80 * 6, 1e-3));
    expect(part.measurement!.centre!.z, closeTo(43, 1e-6)); // where it is

    // Back to the model, and there again: nothing of either stays selected.
    await tap(tester, 'sheetTab-0');
    expect([s.assembly, s.selection], [0, isEmpty]);
    expect(find.byKey(const Key('newSketch')), findsOneWidget);
    final all = doc.list('assembly').single;
    await tap(tester, 'sheetTab-$all');
    expect(s.assembly, all);
    await tap(tester, 'assemblyMenu');
    await tap(tester, 'assembly-delete');
    expect([s.assembly, doc.list('instance'), doc.list('mate')], [0, isEmpty, isEmpty]);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('parts of another document, a sheet of the assembly, its parts list and STEP', (tester) async {
    final dialogs = FakeFileDialogs();
    final s = await start(tester, dialogs: dialogs);
    final doc = s.document;
    await tap(tester, 'newAssembly');
    await assembly(tester, s);

    final other = AiocadDocument.create(AiocadCore.instance!);
    addTearDown(other.dispose);
    other.edit('Knob', () {
      final v = other.createEntity('variable', name: 'size');
      other.setString(v, 'expression', '25 mm');
      final knob = other.addBox(width: 20, depth: 20, height: 10, name: 'Knob');
      other.setExpression(boxPart(other, knob, 'height'), 'length', 'size');
    });
    final path = p.join(root.path, 'knob.aiocad');
    await tester.runAsync(() => other.save(path).result);
    dialogs.nextModel = PickedDocument(name: 'knob.aiocad', path: path);
    await tap(tester, 'addPart');
    await tap(tester, 'addPartFromFile');
    await settleUntil(tester, () => doc.listIn('instance', s.assembly).length == 3, 'the knob');
    final knob = doc.listIn('instance', s.assembly).last;
    expect(s.nameOf(knob), 'Knob');
    expect(s.assembly, isNot(0)); // it still shows
    expect(doc.list('variable').map(s.nameOf), ['size']);
    await settleUntil(tester, () => !doc.partBusy, 'its solid');
    expect(doc.partState.box!.$2.z, closeTo(40, 1e-5));
    s.undo(); // the copy and the part are one step
    expect((s.bodies.length, doc.listIn('instance', s.assembly).length), (2, 2));
    s.redo();
    await settleUntil(tester, () => !doc.partBusy, 'its solid again');

    // A sheet of it.
    final all = s.assembly;
    await tap(tester, 'newSheet');
    expect(find.text('Assembly 1: three views and a 3D view'), findsWidgets);
    await tap(tester, 'sheetCreate');
    await settleUntil(tester, () => s.sheet != 0 && !doc.partBusy, 'the sheet');
    final views = s.here('view');
    expect(views, hasLength(4));
    expect({for (final v in views) doc.getRef(v, 'assembly').id}, {all});
    s.selected = views.first;
    await settle(tester);
    await tap(tester, 'shown-${views.first}');
    await tap(tester, 'shows-$knob');
    expect(doc.getRefs(views.first, 'hidden'), [knob]);

    // Its parts list.
    final draft = tester.widget<DraftViewport>(find.byType(DraftViewport)).draft;
    draft
      ..submit('table')
      ..submit('assembly')
      ..submit('250,150');
    await settle(tester);
    expect(draft.message, isNull);
    final table = s.here('table').single;
    expect((doc.getString(table, 'source'), doc.getRef(table, 'of').id), ('assembly', all));
    await tap(tester, 'prop-source-$table');
    await tester.tap(find.text('Rooms of the plan').last);
    await tabs(tester);
    expect((doc.getString(table, 'source'), doc.getRef(table, 'of').id), ('rooms', 0));

    // STEP is of what shows.
    await tap(tester, 'sheetTab-$all');
    await tap(tester, 'menu');
    await tap(tester, 'menu-export');
    await tap(tester, 'menu-export-step');
    await settleUntil(tester, () => dialogs.exported.isNotEmpty, 'the file');
    final step = String.fromCharCodes(dialogs.exported['Assembly 1.step']!);
    expect('NEXT_ASSEMBLY_USAGE_OCCURRENCE'.allMatches(step), hasLength(greaterThanOrEqualTo(3)));
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);

  testWidgets('on a phone', (tester) async {
    final s = await start(tester, size: const Size(390, 844));
    expect(find.byKey(const Key('sheetList')), findsNothing);
    await tap(tester, 'menu');
    await tap(tester, 'menu-new-assembly');
    await assembly(tester, s);
    final [box, lid] = s.document.listIn('instance', s.assembly);
    final part = partOf(tester);
    await tap(tester, 'addMate');
    await hit(tester, face(s, box, 'end'));
    await hit(tester, face(s, lid, 'start'));
    await settleUntil(tester, () => !s.document.partBusy, 'the places');
    final mate = part.assembly.mate;
    expect(tester.takeException(), isNull); // the bar fits
    await tap(tester, 'mateDone');
    await tap(tester, 'objectsSheet');
    await tap(tester, 'mate-menu-$mate');
    await tap(tester, 'assembly-edit'); // closes the list, which covers the view
    expect(find.byKey(const Key('assemblyTree')), findsNothing);
    expect(part.assembly.mate, mate);
    await tap(tester, 'mateCancel');
    s.selected = lid;
    await settle(tester);
    expect(find.byKey(const Key('offerFix')), findsOneWidget);
    await tap(tester, 'propertiesSheet');
    expect(find.byKey(Key('prop-at-x-$lid')), findsOneWidget);
    await tester.tapAt(const Offset(200, 60));
    await tabs(tester);
    await tap(tester, 'sheetList');
    await tap(tester, 'sheetTab-0');
    expect(s.assembly, 0);
    expect(tester.takeException(), isNull);
  }, skip: engineSkip);
}
