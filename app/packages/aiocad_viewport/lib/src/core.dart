// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:ffi';
import 'dart:io';

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';

export 'aiocad_core_bindings.g.dart' show AC_BACKEND_DEFAULT, AC_BACKEND_OPENGL, AC_BACKEND_VULKAN, AC_BACKEND_METAL;

/// Raised when an engine call returns a non-zero status.
class AiocadCoreException implements Exception {
  AiocadCoreException(this.status, this.message);
  final int status;
  final String message;
  @override
  String toString() => 'AiocadCoreException($status): $message';
}

/// Thin, synchronous wrapper over the engine's C ABI. Only cheap calls belong here (ADR-009).
class AiocadCore {
  AiocadCore._(this.raw);

  /// Generated bindings, for callers that need the full C API (e.g. the viewport).
  final AiocadCoreBindings raw;

  static AiocadCore? _instance;
  static Object? _loadError;

  /// The engine, or null if the native library is not available on this platform/build.
  static AiocadCore? get instance {
    if (_instance != null || _loadError != null) return _instance;
    try {
      _instance = AiocadCore._(AiocadCoreBindings(_open(null)));
    } catch (e) {
      _loadError = e;
    }
    return _instance;
  }

  /// Why [instance] is null, if it is.
  static Object? get loadError => _loadError;

  /// Opens the engine from an explicit library path (tests).
  static AiocadCore openAt(String path) => AiocadCore._(AiocadCoreBindings(_open(path)));

  static DynamicLibrary _open(String? path) {
    if (path != null) return DynamicLibrary.open(path);
    if (Platform.isAndroid || Platform.isLinux) return DynamicLibrary.open('libaiocad_core.so');
    if (Platform.isWindows) return DynamicLibrary.open('aiocad_core.dll');
    throw UnsupportedError('The AIO-CAD engine is not bundled for ${Platform.operatingSystem} yet (M1).');
  }

  String get version => raw.ac_version().cast<Utf8>().toDartString();
  String get occtVersion => raw.ac_occt_version().cast<Utf8>().toDartString();
  String get rendererVersion => raw.ac_renderer_version().cast<Utf8>().toDartString();
  String get lastError => raw.ac_last_error().cast<Utf8>().toDartString();

  void check(int status) {
    if (status != AC_OK) throw AiocadCoreException(status, lastError);
  }

  /// Volume in mm³ of an OCCT box (M0 kernel smoke test).
  double boxVolume(double w, double h, double d) {
    return using((arena) {
      final out = arena<Double>();
      check(raw.ac_box_volume(w, h, d, out));
      return out.value;
    });
  }

  /// (triangles, edge segments) of the meshed box.
  (int, int) boxMeshStats(double w, double h, double d) {
    return using((arena) {
      final tris = arena<Int32>();
      final segs = arena<Int32>();
      check(raw.ac_box_mesh_stats(w, h, d, tris, segs));
      return (tris.value, segs.value);
    });
  }
}
