// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  const channel = MethodChannel('io.github.madhurmishra9.aiocad/opened_files');
  final messenger = TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;

  test('parses platform entries', () {
    final copy = OpenedFiles.parse({'path': '/c/a.dxf', 'name': 'a.dxf', 'copy': true})!;
    expect((copy.path, copy.name, copy.isCopy, copy.error), ('/c/a.dxf', 'a.dxf', true, null));
    final inPlace = OpenedFiles.parse({'path': '/u/b.aiocad', 'name': 'b.aiocad', 'copy': false})!;
    expect(inPlace.isCopy, isFalse);
    final failed = OpenedFiles.parse({'name': 'c.dxf', 'error': 'denied'})!;
    expect((failed.path, failed.error), (null, 'denied'));
    expect(OpenedFiles.parse('junk'), isNull);
    expect(OpenedFiles.parse({'path': '/x'}), isNull);
  });

  test('takes waiting files, then files that arrive later, in order', () async {
    final queue = <List<Object?>>[
      [
        {'path': '/c/1.aiocad', 'name': '1.aiocad', 'copy': true},
      ],
      [
        {'path': '/c/2.dxf', 'name': '2.dxf', 'copy': true},
        {'path': '/c/3.dxf', 'name': '3.dxf', 'copy': true},
      ],
    ];
    messenger.setMockMethodCallHandler(channel, (call) async {
      expect(call.method, 'take');
      return queue.isEmpty ? <Object?>[] : queue.removeAt(0);
    });
    final opened = <String>[];
    await OpenedFiles.listen((f) async {
      await Future<void>.delayed(const Duration(milliseconds: 5));
      opened.add(f.name);
    });
    expect(opened, ['1.aiocad']);
    // The platform says more are available.
    await messenger.handlePlatformMessage(
      channel.name,
      const StandardMethodCodec().encodeMethodCall(const MethodCall('available')),
      (_) {},
    );
    await Future<void>.delayed(const Duration(milliseconds: 50));
    expect(opened, ['1.aiocad', '2.dxf', '3.dxf']);
    messenger.setMockMethodCallHandler(channel, null);
  });

  test('platforms without a handler deliver nothing', () async {
    var called = false;
    await OpenedFiles.listen((_) async => called = true);
    expect(called, isFalse);
  });
}
