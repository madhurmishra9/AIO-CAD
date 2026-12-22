// SPDX-License-Identifier: GPL-3.0-or-later
// On-device / desktop integration test (M0 gate): the engine loads, the viewport texture is
// created and the engine produces frames, and orbiting produces more frames.
//
// Linux:   xvfb-run flutter test integration_test/cube_test.dart -d linux
// Android: flutter test integration_test/cube_test.dart -d <emulator-or-device>
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:aio_cad/main.dart';
import 'package:aio_cad/src/m0_spike_page.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('cube renders and orbits', (tester) async {
    final core = AiocadCore.instance;
    expect(core, isNotNull, reason: 'engine failed to load: ${AiocadCore.loadError}');
    expect(core!.boxVolume(120, 80, 40), closeTo(384000, 1e-6));

    final controller = AiocadViewportController();
    await tester.pumpWidget(AiocadApp(home: M0SpikePage(controller: controller)));

    Future<void> waitFor(bool Function() done, String what) async {
      for (var i = 0; i < 300 && !done(); i++) {
        await tester.pump(const Duration(milliseconds: 100));
      }
      expect(done(), isTrue, reason: 'timed out waiting for $what (error: ${controller.error})');
    }

    await waitFor(() => controller.isReady, 'viewport creation');
    await waitFor(() => controller.frameCount > 0, 'first frame');
    expect(find.byType(Texture), findsOneWidget);

    final before = controller.frameCount;
    await tester.drag(find.byKey(const Key('viewport')), const Offset(120, 40));
    await waitFor(() => controller.frameCount > before, 'frame after orbit');

    // ignore: avoid_print
    print('AIOCAD_M0 backend=${controller.backendName} frames=${controller.frameCount}');
    await tester.pumpWidget(const SizedBox());
    controller.dispose();
  });
}
