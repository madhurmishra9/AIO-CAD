// SPDX-License-Identifier: GPL-3.0-or-later
// The M8 flow on every platform: a part, its sheet, and a drawing go to all the formats there are; then
// what helps a person along: the menu of an object, the keys, the guide, About and the log.
//
//   xvfb-run -a flutter test integration_test/release_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/release_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
import 'dart:io';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:aio_cad/src/draft/draft_view.dart' show DraftViewport;
import 'package:aio_cad/src/model/session.dart' show WorkMode;
import 'package:aio_cad/src/ui/pdf_ui.dart' show PdfExportDialog, PdfExportDialogState;
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart' hide Flow;
import 'package:path/path.dart' as p;

import 'part_flow_test.dart' show Flow, screenshots;

/// --dart-define=AIOCAD_SAVE_EXPORTS_TO=DIR: also copies the exported files there (desktop only), for
/// checks by other programs.
const saveTo = String.fromEnvironment('AIOCAD_SAVE_EXPORTS_TO');

extension on Flow {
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

  /// Export…, and one of its formats.
  Future<void> openExport(String format) async {
    tester.state<ScaffoldMessengerState>(find.byType(ScaffoldMessenger)).clearSnackBars();
    dialogs.exported.clear();
    await tap('menu');
    await tap('menu-export');
    await tap('menu-export-$format');
  }

  Future<List<int>> exported(String extension) async {
    await waitFor(() => dialogs.exported.isNotEmpty, 'the .$extension file');
    await settle();
    final MapEntry(key: name, value: bytes) = dialogs.exported.entries.single;
    expect(p.extension(name), '.$extension');
    if (saveTo.isNotEmpty) {
      Directory(saveTo).createSync(recursive: true);
      File(p.join(saveTo, name)).writeAsBytesSync(bytes);
    }
    return bytes;
  }

  Future<PdfExportDialogState> page() async {
    await waitFor(() => find.byKey(const Key('pdf-preview')).evaluate().isNotEmpty, 'the preview');
    return tester.state<PdfExportDialogState>(find.byType(PdfExportDialog));
  }
}

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a part, its sheet and a drawing in all formats', (tester) async {
    final f = await Flow.start(tester);
    final Flow(:s, :doc, :tap, :built, :settle, :waitFor) = f;

    // --- a base of 80 × 50 × 20 with a block on it
    late int base, block;
    s.edit('Parts', () {
      base = doc.addBox(width: 80, depth: 50, height: 20, name: 'Base');
      block = doc.addBox(x: 20, y: 10, z: 20, width: 30, depth: 30, height: 15, name: 'Block');
      doc
        ..setColour(base, 'colour', const RgbaColour(0x3366CCFF))
        ..setColour(block, 'colour', const RgbaColour(0xCC6633FF));
    });
    await built();
    f.part.clear();
    f.vp.fitAll();
    await settle();

    await tap('menu');
    await tap('menu-export');
    await f.shot('formats');
    Navigator.of(tester.element(find.byKey(const Key('exportFormats')))).pop();
    await settle();

    String text(List<int> bytes) => String.fromCharCodes(bytes);
    await f.openExport('iges');
    expect(text(await f.exported('igs')), allOf(contains('Base'), contains('Block')));
    await f.openExport('gltf');
    await tap('stlExport');
    expect(text(await f.exported('glb')), allOf(startsWith('glTF'), contains('Base'), contains('Block')));
    await f.openExport('obj');
    await tap('stlExport');
    expect(text(await f.exported('zip')), startsWith('PK'));

    // --- what the 3D view shows, as a picture
    if (f.hasViewport) {
      await f.openExport('picture');
      final png = await f.exported('png');
      final image = (await tester.runAsync(() async {
        final codec = await ui.instantiateImageCodec(Uint8List.fromList(png));
        final image = (await codec.getNextFrame()).image;
        return (image.width, image.height, (await image.toByteData())!.buffer.asUint8List());
      }))!;
      final (w, h, pixels) = image;
      final size = tester.getSize(f.view) * tester.view.devicePixelRatio;
      expect((w - size.width).abs() + (h - size.height).abs(), lessThan(3));
      var blue = 0, orange = 0;
      for (var i = 0; i < pixels.length; i += 4) {
        if (pixels[i + 2] > pixels[i] + 40) blue++;
        if (pixels[i] > pixels[i + 2] + 40) orange++;
      }
      expect(blue, greaterThan(w * h ~/ 100));
      expect(orange, greaterThan(w * h ~/ 400));
      await built(); // it still draws to the screen
      f.vp.fitAll();
      final [sketch, step, ...] = doc.steps;
      final outline = doc.listIn('polyline', sketch).single;
      await f.shows((x: 0, y: 0, z: 10), '$step/$outline:s0&$step/$outline:s3');
    } else {
      await tap('menu');
      await tap('menu-export');
      expect(find.byKey(const Key('menu-export-picture')), findsNothing);
      Navigator.of(tester.element(find.byKey(const Key('exportFormats')))).pop();
      await settle();
    }

    // --- a sheet of it, as SVG
    tester.state<ScaffoldMessengerState>(find.byType(ScaffoldMessenger)).clearSnackBars(); // it is in the way
    await settle();
    if (f.phone) {
      await tap('menu');
      await tap('menu-new-sheet');
    } else {
      await tap('newSheet');
    }
    await tester.ensureVisible(find.byKey(const Key('sheetCreate')));
    await settle();
    await tester.tap(find.byKey(const Key('sheetCreate')));
    await settle();
    await waitFor(() => s.sheet != 0, 'the sheet');
    await built();
    await settle(10);
    await f.openExport('svg');
    await tap('pdf-export');
    expect(text(await f.exported('svg')).contains('<svg xmlns="http://www.w3.org/2000/svg" width="420mm" height="297mm"'), isTrue);

    // --- a drawing of 900 × 60, over several pages; then as a picture of its own size
    s.sheet = 0;
    s.mode = WorkMode.draft;
    await settle();
    s.edit('Rail', () {
      final outline = doc.createEntity('polyline');
      doc
        ..setPoints(outline, 'vertices', const [PointW(0, 0), PointW(900, 0), PointW(900, 60), PointW(0, 60)])
        ..setBool(outline, 'closed', true);
    });
    await settle();
    await f.openExport('pdf');
    var state = await f.page();
    Future<void> choose(String field, String value) async {
      await tester.ensureVisible(find.byKey(Key(field)));
      await settle();
      await tester.tap(find.byKey(Key(field)));
      await settle();
      await tester.tap(find.text(value).last);
      await settle();
    }

    await choose('pdf-scale', '1:1');
    await tester.ensureVisible(find.byKey(const Key('pdf-tiles')));
    await settle();
    await tester.tap(find.byKey(const Key('pdf-tiles')));
    await waitFor(() => find.byKey(const Key('pdf-next')).evaluate().isNotEmpty, 'several pages');
    final pages = state.preview!.layout.pages;
    expect(pages, greaterThan(2));
    await tap('pdf-next');
    await waitFor(() => state.preview!.layout.page == 1 && !state.loading, 'the second page');
    await f.shot('pages');
    await tap('pdf-export');
    expect(text(await f.exported('pdf')), contains('/Count $pages'));

    await f.openExport('png');
    state = await f.page();
    await waitFor(() => !state.loading, 'the preview');
    expect(state.options.paper, paperOfDrawing);
    await f.shot('png');
    await tap('pdf-export');
    expect((await f.exported('png')).sublist(1, 4), 'PNG'.codeUnits);

    // --- a room with a finish, in 3D: the materials' colours, then the layers'
    s.mode = WorkMode.plan;
    late int walls;
    s.edit('Room', () {
      walls = doc.createEntity('layer', name: 'Walls');
      doc.setColour(walls, 'colour', const RgbaColour(0xC0302EFF));
      const v = [Point2(0, 2000), Point2(5000, 2000), Point2(5000, 6000), Point2(0, 6000)];
      for (var i = 0; i < 4; i++) {
        final wall = doc.createEntity('wall');
        doc
          ..setPoint(wall, 'start', v[i])
          ..setPoint(wall, 'end', v[(i + 1) % 4])
          ..setRef(wall, 'layer', EntityRef(walls));
        if (i == 1) doc.setColour(wall, 'colour', const RgbaColour(0x4E8F5BFF));
      }
      final room = doc.createEntity('room', name: 'Study');
      doc
        ..setPoint(room, 'label', const Point2(2500, 4000))
        ..setString(room, 'finish', 'Teak');
      doc.createEntity('layer', name: 'Unused');
    });
    await settle();
    tester.state<ScaffoldMessengerState>(find.byType(ScaffoldMessenger)).clearSnackBars();
    await tap('toggle3d');
    await settle(10);
    await f.shot('materials');
    await tap('preview-colours');
    await settle(10);
    expect(s.planByLayer, isTrue);
    await f.shot('layers');
    await tap('toggle3d');

    // --- what nothing uses goes
    await tap('menu');
    await tap('menu-purge');
    await f.shot('unused');
    await tap('purge-remove');
    expect([for (final id in doc.list('layer')) doc.entityName(id)], ['0', 'Walls']);

    // --- a long press on a wall: its menu
    tester.state<ScaffoldMessengerState>(find.byType(ScaffoldMessenger)).clearSnackBars();
    f.vp.fitAll();
    await settle(10);
    if (f.hasViewport) {
      final wall = doc.list('wall').first;
      s.selection = const [];
      final view = find.byType(DraftViewport);
      final at = tester.getTopLeft(view) + f.vp.view2d.value.worldToScreen(const Point2(2000, 2000));
      final press = await tester.startGesture(at);
      await tester.pump(const Duration(milliseconds: 700));
      await press.up();
      await settle(10);
      expect(s.selection, [wall]);
      await f.shot('menu');
      await tap('here-delete');
      expect(doc.exists(wall), isFalse);
      s.undo();
      await settle();
    }
    await tap('menu');
    await tap('menu-keys');
    await f.shot('keys');
    Navigator.of(tester.element(find.byKey(const Key('keysList')))).pop();
    await settle();

    // --- the guide: its pages come with the app
    Future<void> back(Key inside) async {
      Navigator.of(tester.element(find.byKey(inside))).pop();
      await settle();
    }

    await tap('menu');
    await tap('menu-guide');
    await f.shot('guide');
    await tap('guide-drawing');
    const page = Key('guide-text-drawing');
    await waitFor(() => find.byKey(page).evaluate().isNotEmpty, 'a page of the guide');
    await f.shot('guide-page');
    await back(page);
    await back(const Key('guide-drawing'));

    // --- About: what the engine says of itself, and the log of this session
    await tap('menu');
    await tap('menu-about');
    // On a small screen both are further down, and there only once they are scrolled to.
    Future<void> scrollTo(Key key) async {
      await tester.scrollUntilVisible(find.byKey(key), 150, scrollable: find.byType(Scrollable).first);
      await settle();
    }

    await scrollTo(const Key('diagnostics'));
    final diagnostics = tester.widget<SelectableText>(find.byKey(const Key('diagnostics'))).data!;
    expect(diagnostics, contains(AiocadCore.instance!.version));
    await scrollTo(const Key('showLog'));
    await tap('showLog');
    const log = Key('logText');
    await waitFor(() => find.byKey(log).evaluate().isNotEmpty, 'the log');
    await f.shot('log');
    await back(log);
    await back(const Key('showLog'));
    expect(tester.takeException(), isNull);
    debugPrint('release_flow: done');
  });
}
