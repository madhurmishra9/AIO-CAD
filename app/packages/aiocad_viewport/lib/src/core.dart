// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:ffi';
import 'dart:io';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';

export 'aiocad_core_bindings.g.dart' show AC_BACKEND_DEFAULT, AC_BACKEND_OPENGL, AC_BACKEND_VULKAN, AC_BACKEND_METAL;

/// Raised when an engine call returns a non-zero status.
class AiocadCoreException implements Exception {
  AiocadCoreException(this.status, this.message);
  final int status;
  final String message;

  /// Constraints refused the edit ([AiocadDocument.conflicts] names them).
  bool get refusedByRules => status == AC_ERR_CONFLICT || refusedAsRedundant;

  /// A new constraint or driving dimension says nothing new ([AiocadDocument.strictRules]).
  bool get refusedAsRedundant => status == AC_ERR_REDUNDANT;

  @override
  String toString() => 'AiocadCoreException($status): $message';
}

/// Thin, synchronous wrapper over the engine's C ABI. Only cheap calls belong here (ADR-009).
class AiocadCore {
  AiocadCore._(this.library) : raw = AiocadCoreBindings(library) {
    final path = Directory.systemTemp.path.toNativeUtf8();
    raw.ac_set_scratch_dir(path.cast());
    calloc.free(path);
  }

  /// The loaded engine library (for native finalizers).
  final DynamicLibrary library;

  /// Generated bindings, for callers that need the full C API (e.g. the viewport).
  final AiocadCoreBindings raw;

  static AiocadCore? _instance;
  static Object? _loadError;

  /// The engine, or null if the native library is not available on this platform/build.
  static AiocadCore? get instance {
    if (_instance != null || _loadError != null) return _instance;
    try {
      // Host tests (`flutter test`) have no bundled engine; they point at a built core instead.
      _instance = AiocadCore._(_open(Platform.environment['AIOCAD_CORE_LIB']));
    } catch (e) {
      _loadError = e;
    }
    return _instance;
  }

  /// Why [instance] is null, if it is.
  static Object? get loadError => _loadError;

  /// Opens the engine from an explicit library path (tests).
  static AiocadCore openAt(String path) => AiocadCore._(_open(path));

  static DynamicLibrary _open(String? path) {
    if (path != null) return DynamicLibrary.open(path);
    if (Platform.isAndroid || Platform.isLinux) return DynamicLibrary.open('libaiocad_core.so');
    if (Platform.isWindows) return DynamicLibrary.open('aiocad_core.dll');
    if (Platform.isIOS || Platform.isMacOS) {
      // The plugin links AIOCADCore.framework, so the engine is loaded with the app.
      final process = DynamicLibrary.process();
      if (process.providesSymbol('ac_version')) return process;
      return DynamicLibrary.open('AIOCADCore.framework/AIOCADCore');
    }
    throw UnsupportedError('The AIO-CAD engine is not available on ${Platform.operatingSystem}.');
  }

  String get version => raw.ac_version().cast<Utf8>().toDartString();
  /// From now on, a crash of the process adds what happened and where to the file at [path]. Nothing is sent.
  void startCrashLog(String path) => using((arena) => check(raw.ac_crash_log_start(path.toNativeUtf8(allocator: arena).cast())));

  String get occtVersion => raw.ac_occt_version().cast<Utf8>().toDartString();
  String get rendererVersion => raw.ac_renderer_version().cast<Utf8>().toDartString();
  String get lastError => raw.ac_last_error().cast<Utf8>().toDartString();

  void check(int status) {
    if (status != AC_OK) throw AiocadCoreException(status, lastError);
  }

  /// Reads a string through the C ABI's string-out convention (buffer, capacity, length). Another
  /// thread may give it a longer text between two calls, so it is read until it fits.
  String readString(int Function(Pointer<Char> buf, int capacity, Pointer<Size> outLen) call) => using((arena) {
        final len = arena<Size>();
        for (var capacity = 256;; capacity = len.value + 64) {
          final buf = arena<Char>(capacity);
          check(call(buf, capacity, len));
          if (len.value < capacity) return buf.cast<Utf8>().toDartString(length: len.value);
        }
      });

  /// The SHA-256 checksum of [bytes], hexadecimal.
  String checksum(Uint8List bytes) => using((arena) {
        final data = arena<Uint8>(bytes.isEmpty ? 1 : bytes.length), out = arena<Uint8>(65);
        data.asTypedList(bytes.length).setAll(0, bytes);
        check(raw.ac_checksum(data, bytes.length, out.cast(), 65));
        return out.cast<Utf8>().toDartString();
      });

  /// Highest `.aiocad` schema this engine reads, and the one it writes.
  int get fileSchemaVersion => raw.ac_file_schema_version();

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
