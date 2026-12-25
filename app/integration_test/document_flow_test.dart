// SPDX-License-Identifier: GPL-3.0-or-later
// The M1 document flow on every platform:
// new → add a box → edit → undo/redo → save → close → reopen → compare; then autosave → "crash" →
// recovery. Runs at the device's own size, so phones get the phone layout and desktops the wide one.
// File dialogs are faked (no user to answer them). Phones and tablets save into app storage, as
// the real app does (KNOWN_GAPS G20).
//
//   xvfb-run -a flutter test integration_test/document_flow_test.dart -d linux
//   xvfb-run -a flutter test integration_test/document_flow_test.dart -d linux --dart-define=AIOCAD_TEST_PHONE=true
//   flutter test integration_test/document_flow_test.dart -d <device>   (android, ios, macos, windows)
import 'dart:io';

import 'package:aio_cad/main.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../test/support.dart';

/// --dart-define=AIOCAD_TEST_PHONE=true runs the phone variant on a desktop: a 390×844 view and
/// saving into app storage.
const testPhone = bool.fromEnvironment('AIOCAD_TEST_PHONE');

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('new, edit, undo, save, reopen, recover', (tester) async {
    expect(AiocadCore.instance, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    final mobile = testPhone || Platform.isAndroid || Platform.isIOS;
    if (testPhone) {
      tester.view.physicalSize = const Size(390, 844) * tester.view.devicePixelRatio;
      addTearDown(tester.view.resetPhysicalSize);
    }
    final root = Directory.systemTemp.createTempSync('aiocad_flow');
    addTearDown(() => root.deleteSync(recursive: true));
    final dialogs = FakeFileDialogs(savesInAppStorage: mobile);

    Future<void> settle([int rounds = 6]) async {
      for (var i = 0; i < rounds; i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
    }

    Future<void> waitFor(bool Function() done, String what) async {
      for (var i = 0; i < 100 && !done(); i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
      expect(done(), isTrue, reason: 'timed out waiting for $what');
    }

    Future<AiocadAppState> launch({bool resetPreferences = true}) async {
      final services = await testServices(root: root, dialogs: dialogs, resetPreferences: resetPreferences);
      await tester.pumpWidget(AiocadApp(services: services));
      await settle();
      return tester.state<AiocadAppState>(find.byType(AiocadApp));
    }

    // Phones show properties in a sheet; wider screens in the side panel.
    Future<void> showProperties() async {
      final sheet = find.byKey(const Key('propertiesSheet'));
      if (sheet.evaluate().isNotEmpty) {
        await tester.tap(sheet);
        await settle(8);
      }
    }

    Future<void> hideProperties() async {
      if (find.byKey(const Key('propertiesSheet')).evaluate().isNotEmpty) {
        Navigator.of(tester.element(find.byKey(const Key('propertiesPanel')))).pop();
        await settle(8);
      }
    }

    Future<void> typeInto(Key field, String text) async {
      await tester.scrollUntilVisible(
        find.byKey(field),
        100,
        scrollable: find.descendant(of: find.byKey(const Key('propertiesPanel')), matching: find.byType(Scrollable)).first,
      );
      await tester.enterText(find.descendant(of: find.byKey(field), matching: find.byType(EditableText)), text);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await settle();
    }

    // --- new document, one box, an edit, undo and redo
    var app = await launch();
    await tester.tap(find.byKey(const Key('newDocument')));
    await settle();
    await tester.tap(find.byKey(const Key('addBox')));
    await settle();
    var s = app.workspace.active!;
    Key sizeField(int body, String size) => Key('prop-length-${boxPart(s.document, body, size)}');
    final box = s.bodies.single;
    await showProperties();
    await typeInto(sizeField(box, 'width'), '55');
    expect(boxSize(s.document, box, 'width'), 55);
    await hideProperties();

    await tester.tap(find.byKey(const Key('undo')));
    await settle();
    expect(boxSize(s.document, box, 'width'), 120);
    await tester.tap(find.byKey(const Key('redo')));
    await settle();
    expect(boxSize(s.document, box, 'width'), 55);

    // --- save
    if (mobile) {
      await tester.tap(find.byKey(const Key('save')));
      await settle();
      await tester.enterText(
        find.descendant(of: find.byKey(const Key('askText')), matching: find.byType(EditableText)),
        'flow',
      );
      await tester.tap(find.byKey(const Key('askTextOk')));
    } else {
      dialogs.nextSavePath = p.join(root.path, 'flow.aiocad');
      await tester.tap(find.byKey(const Key('save')));
    }
    await waitFor(() => !s.isDirty && s.title == 'flow', 'the save'); // the title follows it

    // --- close and reopen from the start screen (recent files, or "On this device")
    await tester.tap(find.byKey(const Key('menu')));
    await settle();
    await tester.ensureVisible(find.byKey(const Key('menu-close'))); // it scrolls on small screens
    await tester.pump();
    await tester.tap(find.byKey(const Key('menu-close')));
    await settle();
    expect(app.workspace.sessions, isEmpty);
    await tester.tap(find.text('flow').first);
    await waitFor(() => app.workspace.active != null, 'the reopened document');
    s = app.workspace.active!;
    expect(boxSize(s.document, s.bodies.single, 'width'), 55);
    expect(s.isDirty, isFalse);
    expect(s.document.canUndo, isFalse);

    // --- an unsaved edit, autosaved, survives a "crash" (the app goes away without closing)
    s.selected = s.bodies.single; // a reopened document starts with nothing selected
    await settle();
    await showProperties();
    await typeInto(sizeField(s.bodies.single, 'height'), '9');
    await hideProperties();
    await app.workspace.autosaveAll();
    await tester.pumpWidget(const SizedBox());
    await settle();

    app = await launch(resetPreferences: false);
    await waitFor(() => app.workspace.recoveries.isNotEmpty, 'the recovery entry');
    expect(find.text('Recover unsaved changes'), findsOneWidget);
    await tester.tap(find.byKey(Key('recover-${app.workspace.recoveries.single.key}')));
    await waitFor(() => app.workspace.active != null, 'the recovered document');
    s = app.workspace.active!;
    expect(boxSize(s.document, s.bodies.single, 'height'), 9);
    expect(s.isDirty, isTrue);

    // ignore: avoid_print
    print('AIOCAD_M1 document flow passed (${mobile ? 'app storage' : 'file dialogs'})');
    await tester.pumpWidget(const SizedBox());
  });
}
