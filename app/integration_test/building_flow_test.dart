// SPDX-License-Identifier: GPL-3.0-or-later
// The M6b flow on every platform: a two-storey house. A scanned plan made true to scale; walls, a door and a U-shaped stair on the
// ground floor, copied up to a first floor, which the stair opens; a hip roof on top; walking from
// the ground up the stair; both floors on one sheet; save, close and reopen.
//
//   xvfb-run -a flutter test integration_test/building_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/building_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/building_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/plan/preview_3d.dart';
import 'package:aio_cad/src/services/file_dialogs.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart' show LogicalKeyboardKey;
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../test/support.dart';

/// --dart-define=AIOCAD_TEST_PHONE=true runs the phone variant on a desktop.
const testPhone = bool.fromEnvironment('AIOCAD_TEST_PHONE');

/// --dart-define=AIOCAD_EXPECT_NO_VIEWPORT=true: the platform has no viewport (KNOWN_GAPS G13, G25).
const expectNoViewport = bool.fromEnvironment('AIOCAD_EXPECT_NO_VIEWPORT');

/// --dart-define=AIOCAD_SCREENSHOTS=true: holds the screen still at some points (see plan_flow_test).
const screenshots = bool.fromEnvironment('AIOCAD_SCREENSHOTS');

/// A scan of an old plan: 10 mm a pixel, 9 m by 7 m of walls half a metre from its edges.
Future<Uint8List> oldPlan() async {
  final recorder = ui.PictureRecorder();
  final c = Canvas(recorder);
  c.drawRect(const Rect.fromLTWH(0, 0, 1000, 800), Paint()..color = const Color(0xFFF3E9D2));
  final ink = Paint()
    ..color = const Color(0xFF3A3F6B)
    ..style = PaintingStyle.stroke
    ..strokeWidth = 14;
  c.drawRect(const Rect.fromLTRB(50, 50, 950, 750), ink);
  c.drawLine(const Offset(550, 50), const Offset(550, 750), ink);
  c.drawArc(const Rect.fromLTRB(150, 650, 350, 850), 4.712, 1.571, true, ink..strokeWidth = 4);
  final image = await recorder.endRecording().toImage(1000, 800);
  return (await image.toByteData(format: ui.ImageByteFormat.png))!.buffer.asUint8List();
}

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('two floors, a stair, a roof, walking up, a sheet of both, save and reopen', (tester) async {
    expect(AiocadCore.instance, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    final mobile = testPhone || Platform.isAndroid || Platform.isIOS;
    if (testPhone) {
      tester.view.physicalSize = const Size(390, 844) * tester.view.devicePixelRatio;
      addTearDown(tester.view.resetPhysicalSize);
    }
    final root = Directory.systemTemp.createTempSync('aiocad_building_flow');
    addTearDown(() => root.deleteSync(recursive: true));
    final dialogs = FakeFileDialogs(savesInAppStorage: mobile);

    Future<void> settle([int rounds = 6]) async {
      for (var i = 0; i < rounds; i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    Future<void> waitFor(bool Function() done, String what, {int tenths = 150}) async {
      for (var i = 0; i < tenths && !done(); i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
      expect(done(), isTrue, reason: 'timed out waiting for $what');
    }

    Future<void> tap(String key) async {
      await tester.ensureVisible(find.byKey(Key(key)));
      await tester.pump();
      await tester.tap(find.byKey(Key(key)));
      await settle();
    }

    Future<void> shot(String name) async {
      if (!screenshots) return;
      await settle(10);
      final marker = File(p.join(root.path, 'aiocad_shot'))..writeAsStringSync(name, flush: true);
      for (var i = 0; i < 200 && marker.existsSync(); i++) {
        await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
        await tester.pump();
      }
      if (marker.existsSync()) marker.deleteSync();
    }

    final services = await testServices(root: root, dialogs: dialogs);
    await tester.pumpWidget(AiocadApp(services: services));
    await settle();
    final app = tester.state<AiocadAppState>(find.byType(AiocadApp));
    await tap('newDocument');
    await tester.tap(find.text('Plan'));
    await settle();
    var s = app.workspace.active!;
    var doc = s.document;
    final vp = tester.widget<DraftViewport>(find.byType(DraftViewport)).viewport;
    if (find.byKey(const Key('commandField')).evaluate().isEmpty) await tap('keyboardToggle');

    Future<void> type(String text) async {
      final field = find.byKey(const Key('commandField'));
      final editable = tester.state<EditableTextState>(find.descendant(of: field, matching: find.byType(EditableText)));
      if (!editable.widget.focusNode.hasFocus) {
        await tester.tap(field);
        await settle(2);
      }
      await tester.enterText(field, text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle(3);
    }

    Future<void> escape() async {
      await tester.sendKeyEvent(LogicalKeyboardKey.escape);
      await settle(2);
    }

    // The floors are in a dialog, on phones in a sheet from below.
    Future<void> closeFloors() async {
      Navigator.of(tester.element(find.byKey(const Key('floorsPanel')))).pop();
      await settle(8);
    }

    final hasViewport = vp.isReady && vp.error == null;
    if (expectNoViewport) expect(hasViewport, isFalse, reason: 'this platform was expected to have no viewport');

    // --- a scanned plan to trace, placed at any size; then 4500 on it are 9 m
    dialogs.nextPicture = PickedDocument(name: 'Old plan.png', bytes: await tester.runAsync(oldPlan));
    await type('im');
    await waitFor(() => find.textContaining('corner of the picture').evaluate().isNotEmpty, 'the picture');
    await type('-250,-250');
    await type('5000');
    await type('0,0');
    await type('4500,0');
    await type('9000');
    final scan = doc.list('image').single;
    expect(doc.entityName(scan), 'Old plan');
    expect(doc.getNumber(scan, 'width'), closeTo(10000, 1e-6));
    expect(doc.getNumber(scan, 'height'), closeTo(8000, 1e-6));
    expect(doc.getPoint(scan, 'position').x, closeTo(-500, 1e-6));
    if (hasViewport) {
      vp.fitAll();
      await settle();
    }
    await shot('b0-scan');
    s.selection = [];
    await settle();

    // --- the ground floor: 9 m × 7 m, an inner wall, the front door, a window, two rooms
    await type('wa');
    for (final pt in ['0,0', '9000,0', '9000,7000', '0,7000']) {
      await type(pt);
    }
    await type('close');
    await type('wa');
    await type('i');
    await type('5000,0');
    await type('5000,7000');
    await escape();
    await type('door');
    await type('2000,0');
    await type('5000,1500');
    await escape();
    await type('window');
    await type('7000,0');
    await escape();
    expect(doc.listIn('wall', 0), hasLength(5));
    expect(doc.listIn('opening', 0), hasLength(3));

    // --- a U-shaped stair in the hall, going up towards the back wall
    await type('st');
    await type('s'); // Shape: L
    await type('s'); // U
    await type('1000'); // its width
    await type('4300,3200');
    await type('90');
    await escape();
    final stair = doc.listIn('stair', 0).single;
    expect(doc.getString(stair, 'kind'), 'u');
    final worked = doc.stairInfo(id: stair);
    expect(worked.rises, 18);
    expect(worked.rise, closeTo(175, 1e-9));
    expect(worked.warning, isEmpty);
    if (hasViewport) {
      vp.fitAll();
      await settle();
    }
    await shot('b1-ground');

    // --- a hip roof over all walls, then the floor copied up with the roof moving to the new one
    await type('roof');
    await type(''); // Enter
    final roof = doc.list('roof').single;
    expect(doc.getPoints(roof, 'vertices'), isEmpty, reason: 'it follows the walls');
    expect(doc.roofInfo(roof).problem, isEmpty);
    s.selection = [];
    await settle();

    await tap('floorSwitcher');
    await tap('floorCopy');
    await tester.enterText(find.byKey(const Key('floorCopyName')), 'First floor');
    await shot('b2-copy');
    await tap('floorCopyOk');
    expect(doc.floors, hasLength(2));
    final first = doc.floors.last;
    expect(first.name, 'First floor');
    expect(first.floor, 3150);
    expect(s.floor, first.id, reason: 'the new floor shows');
    expect(doc.listIn('wall', first.id), hasLength(5));
    expect(doc.listIn('opening', first.id), hasLength(3));
    expect(doc.listIn('stair', first.id), isEmpty);
    expect(doc.getRef(roof, 'owner').id, first.id);
    await shot('b3-floors');
    await closeFloors();

    // What is drawn now is on the first floor: a balcony slab, a beam and a room.
    await type('slab');
    await type('5500,-1300');
    await type('8500,-115');
    await escape();
    await type('beam');
    await type('0,3500');
    await type('5000,3500');
    await escape();
    await type('rm');
    await type('7000,3500');
    await settle();
    await tester.enterText(
      find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
      'Bedroom',
    );
    await tap('askTextOk');
    await escape();
    for (final t in ['slab', 'beam', 'room']) {
      expect(doc.listIn(t, first.id), hasLength(1), reason: t);
      expect(doc.listIn(t, 0), isEmpty, reason: t);
    }
    expect([for (final r in doc.planInfo(floor: first.id).rows) r.name], contains('Bedroom'));
    if (hasViewport) {
      vp.fitAll();
      await settle();
    }
    await shot('b4-first');

    // One step down and up again; the ground floor's own things show.
    await tap('floorDown');
    expect(s.floor, 0);
    await tap('floorUp');
    expect(s.floor, first.id);

    // --- the house in 3D, and walking from below up the stair
    await tap('toggle3d');
    final preview = tester.state<PlanPreviewState>(find.byType(PlanPreview));
    final view = preview.viewport;
    if (hasViewport) {
      await waitFor(() => view.isReady && view.error == null, 'the 3D preview');
      await shot('b5-house');
      s.upToFloor = true;
      s.floor = 0;
      await shot('b6-ground-3d');
      s.upToFloor = false;

      // From the hall to the stair, up its first flight, round the landing and up the second.
      preview.setWalking(true);
      await settle();
      expect(preview.walking, isTrue);
      await waitFor(() => (view.walkState!.eyeHeight - 1600).abs() < 1, 'the ground floor');
      Future<void> walkTo(Point2 to, String what) async {
        for (var i = 0; i < 400; i++) {
          final w = view.walkState!, d = to - w.position;
          final left = math.sqrt(d.x * d.x + d.y * d.y);
          if (left < 60) return;
          final yaw = w.yaw * math.pi / 180, step = math.min(50, left) / left;
          final c = math.cos(yaw), n = math.sin(yaw);
          view.walk((d.x * c + d.y * n) * step, (d.x * n - d.y * c) * step);
          if (i % 10 == 0) await tester.pump();
        }
        fail('did not get to $what: at ${view.walkState!.position}');
      }

      // The path up goes through the middle of both flights.
      final path = worked.path;
      await walkTo(Point2(path.first.x, path.first.y - 500), 'the foot of the stair');
      await walkTo(path[1], 'the landing');
      expect(view.walkState!.eyeHeight, closeTo(1600 + 3150 / 2, 100));
      await shot('b8-landing');
      await walkTo(path[2], 'the second flight');
      await walkTo(Point2(path.last.x, path.last.y - 500), 'the first floor');
      expect(view.walkState!.eyeHeight, closeTo(1600 + 3150, 1), reason: 'upstairs');
      preview.setWalking(false);
      await settle();
    } else {
      s.floor = 0;
      await settle();
    }
    if (find.byKey(const Key('preview-close')).evaluate().isNotEmpty) {
      await tap('preview-close');
    } else {
      await tap('toggle3d');
    }

    // --- both floors on one sheet
    await tap('menu');
    await tap('menu-new-sheet');
    expect(find.byKey(const Key('sheet-floor-0')), findsOneWidget);
    expect(find.byKey(Key('sheet-floor-${first.id}')), findsOneWidget);
    await tap('sheetCreate');
    await waitFor(() => s.sheet != 0, 'the sheet');
    final views = [
      for (final v in doc.list('view'))
        if (doc.getRef(v, 'owner').id == s.sheet) v,
    ];
    expect({for (final v in views) doc.getRef(v, 'floor').id}, {0, first.id});
    await shot('b7-sheet');

    // --- save, close, reopen
    if (mobile) {
      await tap('save');
      await tester.enterText(
        find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
        'two-storeys',
      );
      await tap('askTextOk');
    } else {
      dialogs.nextSavePath = p.join(root.path, 'two-storeys.aiocad');
      await tap('save');
    }
    await waitFor(() => !s.isDirty, 'the save');
    await tap('menu');
    await tap('menu-close');
    await waitFor(() => find.text('two-storeys').evaluate().isNotEmpty, 'the recent file');
    await tester.tap(find.text('two-storeys').first);
    await waitFor(() => app.workspace.active != null, 'the reopened document');
    s = app.workspace.active!;
    doc = s.document;
    expect([for (final f in doc.floors) f.name], ['Ground floor', 'First floor']);
    expect(doc.pictureSize(doc.getString(doc.listIn('image', 0).single, 'media')), (width: 1000, height: 800));
    expect(doc.listIn('stair', 0), hasLength(1));
    expect(doc.listIn('roof', doc.floors.last.id), hasLength(1));
    expect(doc.list('sheet'), hasLength(1));

    // ignore: avoid_print
    print('AIOCAD_M6B building flow passed (${hasViewport ? 'with' : 'no'} viewport)');
    await tester.pumpWidget(const SizedBox());
  });
}
