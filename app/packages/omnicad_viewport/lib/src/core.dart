import 'dart:ffi';
import 'dart:io';

import 'package:ffi/ffi.dart';

import 'omnicad_core_bindings.g.dart';

export 'omnicad_core_bindings.g.dart' show OC_BACKEND_DEFAULT, OC_BACKEND_OPENGL, OC_BACKEND_VULKAN, OC_BACKEND_METAL;

/// Raised when an engine call returns a non-zero status.
class OmniCoreException implements Exception {
  OmniCoreException(this.status, this.message);
  final int status;
  final String message;
  @override
  String toString() => 'OmniCoreException($status): $message';
}

/// Thin, synchronous wrapper over the engine's C ABI. Only cheap calls belong here (ADR-009).
class OmniCore {
  OmniCore._(this.raw);

  /// Generated bindings, for callers that need the full C API (e.g. the viewport).
  final OmniCoreBindings raw;

  static OmniCore? _instance;
  static Object? _loadError;

  /// The engine, or null if the native library is not available on this platform/build.
  static OmniCore? get instance {
    if (_instance != null || _loadError != null) return _instance;
    try {
      _instance = OmniCore._(OmniCoreBindings(_open(null)));
    } catch (e) {
      _loadError = e;
    }
    return _instance;
  }

  /// Why [instance] is null, if it is.
  static Object? get loadError => _loadError;

  /// Opens the engine from an explicit library path (tests).
  static OmniCore openAt(String path) => OmniCore._(OmniCoreBindings(_open(path)));

  static DynamicLibrary _open(String? path) {
    if (path != null) return DynamicLibrary.open(path);
    if (Platform.isAndroid || Platform.isLinux) return DynamicLibrary.open('libomnicad_core.so');
    if (Platform.isWindows) return DynamicLibrary.open('omnicad_core.dll');
    throw UnsupportedError('The OmniCAD engine is not bundled for ${Platform.operatingSystem} yet (M1).');
  }

  String get version => raw.oc_version().cast<Utf8>().toDartString();
  String get occtVersion => raw.oc_occt_version().cast<Utf8>().toDartString();
  String get rendererVersion => raw.oc_renderer_version().cast<Utf8>().toDartString();
  String get lastError => raw.oc_last_error().cast<Utf8>().toDartString();

  void check(int status) {
    if (status != OC_OK) throw OmniCoreException(status, lastError);
  }

  /// Volume in mm³ of an OCCT box (M0 kernel smoke test).
  double boxVolume(double w, double h, double d) {
    return using((arena) {
      final out = arena<Double>();
      check(raw.oc_box_volume(w, h, d, out));
      return out.value;
    });
  }

  /// (triangles, edge segments) of the meshed box.
  (int, int) boxMeshStats(double w, double h, double d) {
    return using((arena) {
      final tris = arena<Int32>();
      final segs = arena<Int32>();
      check(raw.oc_box_mesh_stats(w, h, d, tris, segs));
      return (tris.value, segs.value);
    });
  }
}
