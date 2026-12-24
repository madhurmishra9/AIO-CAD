// SPDX-License-Identifier: GPL-3.0-or-later
// On-device / desktop integration test: the engine loads; in the app shell a new document with a
// box gets a viewport texture, the engine produces frames, and orbiting produces more frames.
//
// Linux:   xvfb-run flutter test integration_test/cube_test.dart -d linux
// Android: flutter test integration_test/cube_test.dart -d <emulator-or-device>
// macOS:   flutter test integration_test/cube_test.dart -d macos
// Windows: flutter test integration_test/cube_test.dart -d windows
//
// On a machine without a usable GPU driver (the Windows CI runner), pass
// --dart-define=AIOCAD_EXPECT_NO_VIEWPORT=true: the engine must still load, and the viewport must
// report "3D viewport unavailable" instead of crashing (docs/KNOWN_GAPS.md G13).
import 'dart:io';

import 'package:aio_cad/main.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';

import '../test/support.dart';

const expectNoViewport = bool.fromEnvironment('AIOCAD_EXPECT_NO_VIEWPORT');

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a new document with a box renders and orbits', (tester) async {
    final core = AiocadCore.instance;
    expect(core, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    expect(core!.boxVolume(120, 80, 40), closeTo(384000, 1e-6));

    final root = Directory.systemTemp.createTempSync('aiocad_cube');
    addTearDown(() => root.deleteSync(recursive: true));
    final services = await testServices(root: root);
    await tester.pumpWidget(AiocadApp(services: services));
    await tester.pump(const Duration(milliseconds: 200));

    await tester.tap(find.byKey(const Key('newDocument')));
    await tester.pump(const Duration(milliseconds: 200));
    await tester.tap(find.byKey(const Key('addBox')));
    await tester.pump(const Duration(milliseconds: 200));
    final controller = tester.widget<AiocadViewport>(find.byKey(const Key('viewport'))).controller!;

    Future<void> waitFor(bool Function() done, String what) async {
      for (var i = 0; i < 300 && !done(); i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
      expect(done(), isTrue, reason: 'timed out waiting for $what (error: ${controller.error})');
    }

    if (expectNoViewport) {
      await waitFor(() => controller.error != null, 'the viewport error');
      expect(controller.error, contains('3D viewport unavailable'));
      expect(controller.isReady, isFalse);
      // ignore: avoid_print
      print('AIOCAD_M1 viewport unavailable as expected: ${controller.error}');
      await tester.pumpWidget(const SizedBox());
      return;
    }

    await waitFor(() => controller.isReady, 'viewport creation');
    await waitFor(() => controller.frameCount > 0, 'first frame');
    expect(find.byType(Texture), findsOneWidget);

    final before = controller.frameCount;
    await tester.drag(find.byKey(const Key('viewport')), const Offset(120, 40));
    await waitFor(() => controller.frameCount > before, 'frame after orbit');

    // Tapping the box picks its face there, and its body; tapping beside it lets go.
    final session = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace.active!;
    await waitFor(() => !session.document.partBusy, 'the solid');
    await tester.tap(find.byKey(const Key('viewFrom')));
    await tester.pump(const Duration(milliseconds: 500));
    await tester.tap(find.byKey(const Key('view-top')));
    await tester.pump(const Duration(milliseconds: 500));
    final view = find.byKey(const Key('viewport'));
    final top = controller.camera!.project((x: 60, y: 40, z: 40))!;
    final hits = controller.pick3d(top);
    expect(hits.first.ref.kind, 'face');
    expect(hits.first.owner, session.bodies.single);
    expect(hits.first.point.z, closeTo(40, 1e-3));
    await tester.tapAt(tester.getTopLeft(view) + const Offset(4, 4));
    await tester.pump(const Duration(milliseconds: 100));
    expect(session.selected, isNull);
    await tester.tapAt(tester.getTopLeft(view) + top);
    await tester.pump(const Duration(milliseconds: 100));
    expect(session.selected, session.bodies.single);
    final corner = controller.camera!.project((x: 0, y: 40, z: 40))!;
    expect(controller.pick3d(corner).first.ref.kind, 'edge');

    // ignore: avoid_print
    print('AIOCAD_M1 backend=${controller.backendName} frames=${controller.frameCount}');
    await tester.pumpWidget(const SizedBox());
  });
}
