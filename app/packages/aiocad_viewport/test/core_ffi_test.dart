// SPDX-License-Identifier: GPL-3.0-or-later
// Calls the real engine through dart:ffi. Needs a built core:
//   AIOCAD_CORE_LIB=$PWD/../../../build/core/libaiocad_core.so flutter test test/core_ffi_test.dart
// Skipped when AIOCAD_CORE_LIB is not set (plain `flutter test`).
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';

void main() {
  final libPath = Platform.environment['AIOCAD_CORE_LIB'];
  final skip = libPath == null ? 'AIOCAD_CORE_LIB not set' : false;

  group('engine via FFI', () {
    late AiocadCore core;
    setUpAll(() => core = AiocadCore.openAt(libPath!));

    test('reports versions', () {
      expect(core.version, '0.0.1');
      expect(core.occtVersion, startsWith('7.9'));
      expect(core.rendererVersion, isNotEmpty);
    });

    test('OCCT box volume', () {
      expect(core.boxVolume(120, 80, 40), closeTo(384000, 1e-6));
    });

    test('box mesh has 12 triangles and 12 edges', () {
      expect(core.boxMeshStats(40, 30, 20), (12, 12));
    });

    test('errors surface as AiocadCoreException with a message', () {
      expect(
        () => core.boxVolume(-1, 2, 3),
        throwsA(isA<AiocadCoreException>().having((e) => e.message, 'message', contains('positive'))),
      );
    });
  }, skip: skip);
}
