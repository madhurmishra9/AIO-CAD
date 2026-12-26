// SPDX-License-Identifier: GPL-3.0-or-later
// The flow of version 1.1 on every platform: a flange with chamfered corners, an array of holes, a line
// broken and joined again, one object's look given to others; then copied into another drawing, cut and
// pasted there, saved and reopened. Desktops use the keys, phones the menu of a long press.
//
//   xvfb-run -a flutter test integration_test/edit_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/edit_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
import 'dart:math' as math;

import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/src/draft/clipboard.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/ui/keys_ui.dart' show appleKeys;
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart' hide Flow;
import 'package:path/path.dart' as p;

import 'part_flow_test.dart' show Flow;

double dist(Point2 a, Point2 b) => math.sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));

extension on Flow {
  Finder get drawing => find.byType(DraftViewport);
  DraftController get draft => tester.widget<DraftViewport>(drawing).draft;
  AiocadViewportController get view2d => tester.widget<DraftViewport>(drawing).viewport;

  Future<void> startDrafting() async {
    await tester.tap(find.text('Draft'));
    await settle();
  }

  Future<void> type(String text) async {
    final field = find.byKey(const Key('commandField'));
    if (field.evaluate().isEmpty) await tap('keyboardToggle'); // phones: the command line on demand
    final editable = tester.state<EditableTextState>(find.descendant(of: field, matching: find.byType(EditableText)));
    if (!editable.widget.focusNode.hasFocus) {
      await tester.tap(field);
      await settle(2);
    }
    await tester.enterText(field, text);
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await settle(3);
  }

  Future<void> commands(List<String> lines) async {
    for (final l in lines) {
      await type(l);
    }
  }

  /// Everything in view, once the engine has drawn it.
  Future<void> frame(Point2 a, Point2 b) async {
    if (!hasViewport) return;
    await waitFor(() {
      view2d.fitAll();
      final v = view2d.view2d.value;
      final size = tester.getSize(drawing);
      return (v.worldToScreen(a) - v.worldToScreen(b)).distance > 100 &&
          (Offset.zero & size).contains(v.worldToScreen(a)) &&
          (Offset.zero & size).contains(v.worldToScreen(b));
    }, 'the drawing in view');
  }

  /// Picks an object for the tool that runs: a click on it.
  Future<void> pickObject(int id, Point2 on) async {
    if (hasViewport) {
      final at = view2d.view2d.value.worldToScreen(on);
      await waitFor(() => view2d.pickAt(at, radius: 6) == id, 'object $id under the cursor at $on');
      await tester.tapAt(tester.getTopLeft(drawing) + at, kind: PointerDeviceKind.mouse);
    } else {
      draft.tool!.pickEntity(id, on);
      if (draft.tool!.done) draft.enter();
    }
    await settle(3);
  }

  /// Ctrl or ⌘ with a letter, or on phones the entry in the menu of a long press.
  Future<void> clip(LogicalKeyboardKey key, String entry) async {
    if (!phone) {
      final hold = appleKeys ? LogicalKeyboardKey.metaLeft : LogicalKeyboardKey.controlLeft;
      await tester.sendKeyDownEvent(hold);
      await tester.sendKeyEvent(key);
      await tester.sendKeyUpEvent(hold);
      return settle();
    }
    // As in Flow.pick: opening the menu ends the touch with a cancel event of Flutter's own.
    final binding = tester.binding as LiveTestWidgetsFlutterBinding;
    binding.shouldPropagateDevicePointerEvents = true;
    await tester.longPressAt(tester.getCenter(drawing));
    await settle();
    binding.shouldPropagateDevicePointerEvents = false;
    await tap('here-$entry');
  }

  Future<void> copy() => clip(LogicalKeyboardKey.keyC, 'clip');
  Future<void> cut() => clip(LogicalKeyboardKey.keyX, 'cut');
  Future<void> paste() => clip(LogicalKeyboardKey.keyV, 'paste');
}

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a flange: chamfer, array, break, join, match, then copied to another drawing', (tester) async {
    final f = await Flow.start(tester);
    final Flow(:app, :dialogs, :root, :settle, :waitFor, :tap) = f;
    await f.startDrafting();
    final first = f.s, doc = first.document;

    // --- a plate of 120 × 80 with all its corners cut off by 10
    await f.commands(['rec', '0,0', '@120,80']);
    final plate = doc.list('polyline').single;
    await f.frame(Point2.zero, const Point2(120, 80));
    await f.commands(['cha', '10', '', 'a']);
    await f.pickObject(plate, const Point2(60, 0));
    expect(doc.getPoints(plate, 'vertices'), hasLength(8));
    f.draft.escape();

    // --- a hole, and seven more in rows of four
    await f.commands(['c', '15,15', '4']);
    f.draft.select(doc.list('circle'));
    await f.commands(['ar', '4', '2', '30', '50']);
    final holes = doc.list('circle');
    expect(holes, hasLength(8));
    expect(dist(doc.getPoint(holes.last, 'centre'), const Point2(105, 65)), lessThan(1e-9));
    await tap('undo'); // all of them are one step
    expect(doc.list('circle'), hasLength(1));
    await tap('redo');

    // --- a line below, broken and joined again
    f.draft.escape();
    await f.commands(['l', '0,-20', '120,-20', '']);
    final line = doc.list('line').single;
    await f.frame(const Point2(0, -20), const Point2(120, 80));
    await f.type('br');
    await f.pickObject(line, const Point2(60, -20));
    await f.commands(['40,-20', '80,-20']);
    expect(doc.list('line'), hasLength(2));
    f.draft.select(doc.list('line'));
    await f.type('j');
    expect(doc.list('line'), [line]);
    expect(dist(doc.getPoint(line, 'end'), const Point2(120, -20)), lessThan(1e-9));

    // --- the holes get the look of the plate
    final layer = first.edit('layer', () {
      final id = doc.createEntity('layer', name: 'Cut');
      doc
        ..setColour(id, 'colour', const RgbaColour(0xCC2222FF))
        ..setRef(plate, 'layer', EntityRef(id));
      return id;
    });
    f.draft.select([plate]);
    await f.type('ma');
    f.draft.select(holes);
    await f.type('');
    expect(holes.map((h) => doc.getRef(h, 'layer').id).toSet(), {layer});

    // --- copied, into another drawing: placed by its lower left corner
    f.draft.select([plate, ...holes]);
    await settle();
    await f.copy();
    expect(find.text('9 objects copied'), findsOneWidget);
    if (f.phone) {
      await tap('menu');
      await tap('menu-new');
    } else {
      await tester.tap(find.byTooltip('New'));
      await settle();
    }
    expect(app.workspace.active, isNot(first));
    await f.startDrafting();
    final second = f.s, other = second.document;
    await f.paste();
    expect(f.draft.tool, isA<PasteTool>());
    await f.type('100,200');
    expect(second.selection, hasLength(9));
    expect(other.list('circle'), hasLength(8));
    expect(dist(other.getPoint(other.list('circle').first, 'centre'), const Point2(115, 215)), lessThan(1e-9));
    final there = other.list('layer').firstWhere((l) => other.entityName(l) == 'Cut');
    expect(other.getColour(there, 'colour'), const RgbaColour(0xCC2222FF));
    expect(other.getRef(other.list('polyline').single, 'layer').id, there);

    // --- one hole cut out, and put back where it was
    await f.frame(const Point2(100, 200), const Point2(220, 280));
    f.draft.select([other.list('circle').first]);
    await settle();
    await f.cut();
    expect(other.list('circle'), hasLength(7));
    await f.paste();
    await f.type('o');
    expect(other.list('circle'), hasLength(8));
    expect(other.getPoint(other.list('circle').last, 'centre'), const Point2(115, 215));
    expect(doc.list('circle'), hasLength(8), reason: 'the first drawing is as it was');

    // --- saved, closed and reopened
    if (dialogs.savesInAppStorage) {
      await tap('save');
      await tester.enterText(find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)), 'flange');
      await tap('askTextOk');
    } else {
      dialogs.nextSavePath = p.join(root.path, 'flange.aiocad');
      await tap('save');
    }
    await waitFor(() => !second.isDirty, 'the save');
    final path = second.path!;
    await tap('menu');
    await tap('menu-close');
    expect(app.workspace.sessions, [first]);
    final again = (await app.workspace.openPath(path, lookupAppLocalizations(const Locale('en'))))!;
    await settle();
    expect(again.document.list('circle'), hasLength(8));
    expect(again.document.getPoints(again.document.list('polyline').single, 'vertices'), hasLength(8));

    // ignore: avoid_print
    print('AIOCAD_1_1 edit flow passed (${f.phone ? 'menu' : 'keys'}, ${f.hasViewport ? 'picked by clicks' : 'no viewport'})');
    await tester.pumpWidget(const SizedBox());
  });
}
