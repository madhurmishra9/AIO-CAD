// Host widget tests: the native engine is not loaded under `flutter test`, so these check that
// the shell degrades gracefully (no crash, visible "not available" state). Native behaviour is
// covered by integration_test/cube_test.dart and the C++ GoogleTest suite.
import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:omnicad/main.dart';

void main() {
  testWidgets('M0 page shows engine info and a disabled viewport without the native engine', (tester) async {
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('dev.omnicad/viewport'),
      (call) async => throw PlatformException(code: 'unsupported'),
    );
    await tester.pumpWidget(const OmniCadApp());
    await tester.pump(const Duration(milliseconds: 100));
    await tester.pump(const Duration(milliseconds: 100));

    expect(find.text('OmniCAD · M0 spike'), findsOneWidget);
    expect(find.byKey(const Key('engineInfo')), findsOneWidget);
    expect(find.textContaining('not available'), findsWidgets);
    // Let the periodic ticker be disposed cleanly.
    await tester.pumpWidget(const SizedBox());
  });
}
