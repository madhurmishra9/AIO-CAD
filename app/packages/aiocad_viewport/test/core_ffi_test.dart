// SPDX-License-Identifier: GPL-3.0-or-later
// Calls the real engine through dart:ffi. Needs a built core:
//   AIOCAD_CORE_LIB=$PWD/../../../build/core/libaiocad_core.so flutter test test/core_ffi_test.dart
// Skipped when AIOCAD_CORE_LIB is not set (plain `flutter test`).
import 'dart:convert';
import 'dart:ffi';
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
      expect(core.version, '1.0.0');
      expect(core.occtVersion, startsWith('7.9'));
      expect(core.rendererVersion, isNotEmpty);
    });

    test('OCCT box volume', () {
      expect(core.boxVolume(120, 80, 40), closeTo(384000, 1e-6));
    });

    test('box mesh has 12 triangles and 12 edges', () {
      expect(core.boxMeshStats(40, 30, 20), (12, 12));
    });

    test('a text that gets longer while it is read is read whole', () {
      for (final first in [0, 254, 255, 256, 1000]) {
        var length = first;
        String now() => '${'é' * (length ~/ 2)}${'x' * (length % 2)}|';
        final text = core.readString((buf, capacity, len) {
          // What the engine does: as much as fits and a NUL, and how long all of it is.
          final bytes = utf8.encode(now());
          len.value = bytes.length;
          for (var i = 0; i < bytes.length && i < capacity - 1; i++) {
            buf[i] = bytes[i];
          }
          if (capacity > 0) buf[bytes.length < capacity ? bytes.length : capacity - 1] = 0;
          if (length < 3 * first) length += 1 + first ~/ 2; // another thread, right after
          return 0;
        });
        expect(text, endsWith('|'));
        expect(utf8.encode(text).length, greaterThan(first));
      }
    });

    test('errors surface as AiocadCoreException with a message', () {
      expect(
        () => core.boxVolume(-1, 2, 3),
        throwsA(isA<AiocadCoreException>().having((e) => e.message, 'message', contains('positive'))),
      );
    });
  }, skip: skip);
}
