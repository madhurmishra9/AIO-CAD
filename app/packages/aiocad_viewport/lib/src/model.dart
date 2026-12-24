// SPDX-License-Identifier: GPL-3.0-or-later
// 3D files to take parts from: STEP, IGES, STL and OBJ, and other documents (ADR-024).
import 'dart:convert';
import 'dart:ffi';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';
import 'core.dart';
import 'document.dart';
import 'job.dart';

/// One solid of a [ModelFile], or its mesh.
final class ModelPart {
  const ModelPart({
    required this.name,
    required this.colour,
    required this.damaged,
    required this.size,
    required this.volume,
    required this.faces,
  });

  /// May be empty.
  final String name;

  /// RRGGBBAA; 0: the file doesn't say.
  final int colour;

  /// It can't be imported.
  final bool damaged;

  /// Width, depth and height; of a mesh in the file's own unit, else in mm.
  final List<double> size;
  final double volume;

  /// Of a mesh: its triangles.
  final int faces;
}

/// A 3D file that was read: choose from its [parts], then [addTo] documents.
final class ModelFile implements Finalizable {
  ModelFile._(this._core, this._ptr, String info) : _info = jsonDecode(info) as Map<String, dynamic> {
    _finalizers
        .putIfAbsent(
          _core,
          () => NativeFinalizer(
              _core.library.lookup<NativeFunction<Void Function(Pointer<Void>)>>('ac_model_destroy')),
        )
        .attach(this, _ptr.cast(), detach: this);
  }

  static final Map<AiocadCore, NativeFinalizer> _finalizers = {};

  final AiocadCore _core;
  Pointer<ac_model> _ptr;
  final Map<String, dynamic> _info;

  /// The format [read] needs for a file of this name, or null: it isn't another program's 3D file.
  /// For the parts of another document it is `aiocad`.
  static String? formatOf(String name) => switch (name.split('.').last.toLowerCase()) {
        'stp' || 'step' => 'step',
        'igs' || 'iges' => 'iges',
        'stl' => 'stl',
        'obj' => 'obj',
        _ => null,
      };

  /// Reads a file on the worker pool, from its [path] or its [bytes]. [name] is kept to show.
  static AiocadJob<ModelFile> read(AiocadCore core,
      {String? path, Uint8List? bytes, required String format, required String name}) {
    assert((path == null) != (bytes == null));
    return using((arena) {
      final data = bytes == null ? nullptr : arena<Uint8>(bytes.isEmpty ? 1 : bytes.length);
      if (bytes != null) data.asTypedList(bytes.length).setAll(0, bytes);
      return AiocadJob.start(
        core,
        (cb, out) => core.raw.ac_job_read_model(
          path == null ? nullptr : path.toNativeUtf8(allocator: arena).cast(),
          data, // the engine copies the bytes
          bytes?.length ?? 0,
          format.toNativeUtf8(allocator: arena).cast(),
          name.toNativeUtf8(allocator: arena).cast(),
          cb,
          nullptr,
          out,
        ),
        _take,
      );
    });
  }

  static ModelFile _take(AiocadCore core, Pointer<ac_job> job) => using((arena) {
        final out = arena<Pointer<ac_model>>();
        core.check(core.raw.ac_job_take_model(job, out));
        return ModelFile._(core, out.value, core.readString((buf, cap, len) => core.raw.ac_model_info(out.value, buf, cap, len)));
      });

  /// It is another document: its parts come with their steps, just as they are.
  bool get isDocument => _info['format'] == 'aiocad';

  /// It is a mesh, not solids.
  bool get isMesh => _info['mesh'] as bool;

  /// Of a mesh: it encloses something.
  bool get isClosed => _info['closed'] as bool;

  /// Surfaces that enclose nothing, which are left out.
  int get loose => _info['loose'] as int;

  late final List<ModelPart> parts = [
    for (final p in (_info['parts'] as List).cast<Map<String, dynamic>>())
      ModelPart(
        name: p['name'] as String,
        colour: p['colour'] as int,
        damaged: p['damaged'] as bool,
        size: [for (final v in p['size'] as List) (v as num).toDouble()],
        volume: (p['volume'] as num).toDouble(),
        faces: p['faces'] as int,
      ),
  ];

  /// Adds parts as one edit: solids as bodies, a mesh as one object; the file goes into the document.
  /// [which] of [parts] (null: all that can be used); [centre]: over the origin, standing on the
  /// ground; [unnamed]: what to call parts without a name, before their number.
  List<int> addTo(AiocadDocument document,
      {List<int>? which, double scale = 1, bool centre = false, String unnamed = 'Part', String label = 'Import'}) {
    if (_ptr == nullptr) throw StateError('model disposed');
    final options = jsonEncode({'parts': ?which, 'scale': scale, 'centre': centre, 'unnamed': unnamed});
    return using((arena) {
      final capacity = parts.length;
      final ids = arena<Uint64>(capacity == 0 ? 1 : capacity);
      final count = arena<Size>();
      _core.check(_core.raw.ac_document_add_model(document.handle, _ptr, options.toNativeUtf8(allocator: arena).cast(),
          label.toNativeUtf8(allocator: arena).cast(), ids, capacity, count));
      return [for (var i = 0; i < count.value && i < capacity; i++) ids[i]];
    });
  }

  void dispose() {
    if (_ptr == nullptr) return;
    _finalizers[_core]!.detach(this);
    _core.raw.ac_model_destroy(_ptr);
    _ptr = nullptr;
  }
}
