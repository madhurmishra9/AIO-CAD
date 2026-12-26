// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:ffi';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';
import 'package:flutter/foundation.dart' show listEquals;

import 'aiocad_core_bindings.g.dart';
import 'core.dart';
import 'dxf.dart';
import 'job.dart';
import 'part.dart';

export 'aiocad_core_bindings.g.dart'
    show
        AC_ENTITY_DOCUMENT,
        AC_ENTITY_DEFAULT_LAYER,
        AC_ERR_CANCELLED,
        AC_ERR_FORMAT,
        AC_ERR_INVALID_ARGUMENT,
        AC_ERR_IO,
        AC_ERR_NOT_FOUND,
        AC_ERR_STATE;

/// An RGBA colour as stored in documents (0xRRGGBBAA). `0` means "by layer".
final class RgbaColour {
  const RgbaColour(this.rgba);
  static const byLayer = RgbaColour(0);
  final int rgba;
  bool get isByLayer => rgba == 0;
  @override
  bool operator ==(Object other) => other is RgbaColour && other.rgba == rgba;
  @override
  int get hashCode => rgba.hashCode;
  @override
  String toString() => 'RgbaColour(0x${rgba.toRadixString(16).padLeft(8, '0')})';
}

/// A reference to another entity (`0`: none).
final class EntityRef {
  const EntityRef(this.id);
  static const none = EntityRef(0);
  final int id;
  @override
  bool operator ==(Object other) => other is EntityRef && other.id == id;
  @override
  int get hashCode => id.hashCode;
  @override
  String toString() => 'EntityRef($id)';
}

/// A 2D point or vector in millimetres (`AC_VALUE_POINT`).
final class Point2 {
  const Point2(this.x, this.y);
  static const zero = Point2(0, 0);
  final double x, y;
  Point2 operator +(Point2 o) => Point2(x + o.x, y + o.y);
  Point2 operator -(Point2 o) => Point2(x - o.x, y - o.y);
  Point2 operator *(double s) => Point2(x * s, y * s);
  @override
  bool operator ==(Object other) => other is Point2 && other.x == x && other.y == y;
  @override
  int get hashCode => Object.hash(x, y);
  @override
  String toString() => 'Point2($x, $y)';
}

/// A point with a third value: a polyline vertex's bulge or a spline control point's weight
/// (`AC_VALUE_POINTS` items).
final class PointW {
  const PointW(this.x, this.y, [this.w = 0]);
  final double x, y, w;
  Point2 get point => Point2(x, y);
  @override
  bool operator ==(Object other) => other is PointW && other.x == x && other.y == y && other.w == w;
  @override
  int get hashCode => Object.hash(x, y, w);
  @override
  String toString() => 'PointW($x, $y, $w)';
}

/// A reference to a part of an entity (`AC_VALUE_ANCHORS` items, ADR-020): `start`, `end`,
/// `centre`, `mid`, a polyline vertex `v<n>` or segment `s<n>`, or `''` for the whole entity.
final class Anchor {
  const Anchor(this.id, [this.part = '']);
  final int id;
  final String part;
  @override
  bool operator ==(Object other) => other is Anchor && other.id == id && other.part == part;
  @override
  int get hashCode => Object.hash(id, part);

  /// As in the C ABI: `12` or `12:start`.
  @override
  String toString() => part.isEmpty ? '$id' : '$id:$part';

  /// Anchors separated by spaces, as the C ABI gives them.
  static List<Anchor> parseList(String text) => [
        for (final a in text.split(' '))
          if (a.isNotEmpty)
            switch (a.split(':')) {
              [final i, final part] => Anchor(int.parse(i), part),
              _ => Anchor(int.parse(a)),
            },
      ];
}

/// A reference to a face or edge of a body, or to an area of a sketch (`AC_VALUE_SHAPES` items,
/// ADR-012). The engine makes them; [name], [around] and [hint] are its business.
final class ShapeRef {
  const ShapeRef({required this.kind, required this.of, required this.name, this.around = '', this.hint = const []});

  factory ShapeRef.fromJson(Map<String, Object?> j) => ShapeRef(
        kind: j['kind']! as String,
        of: j['of']! as int,
        name: j['name']! as String,
        around: j['around']! as String,
        hint: [for (final x in j['hint']! as List) (x as num).toDouble()],
      );

  /// `face`, `edge` or `area`.
  final String kind;

  /// The body, or the sketch of an area.
  final int of;
  final String name;
  final String around;
  final List<double> hint;

  /// Where the 3D view is cut open ([DocumentParts.setSection]): it can be measured, but it isn't
  /// part of the solid.
  bool get isCut => name.contains('0/cut');

  Map<String, Object?> toJson() => {'kind': kind, 'of': of, 'name': name, 'around': around, 'hint': hint};

  @override
  bool operator ==(Object other) =>
      other is ShapeRef &&
      other.kind == kind &&
      other.of == of &&
      other.name == name &&
      other.around == around &&
      listEquals(other.hint, hint);
  @override
  int get hashCode => Object.hash(kind, of, name, around);
  @override
  String toString() => '$kind of $of: $name';
}

/// Kinds of property values (`AC_VALUE_*`).
enum ValueKind { number, integer, boolean, string, colour, ref, point, points, numbers, anchors, shapes, strings, refs }

/// The result of [AiocadDocument.serialize]: the file bytes and the token that marks the
/// document saved once they are safely written ([AiocadDocument.markSaved]).
/// A DXF import's document and report.
typedef DxfImport = ({AiocadDocument document, DxfReport report});

typedef SerializedDocument = ({Uint8List bytes, int saveToken});

/// A picture in the document, by its checksum, and its size in pixels.
typedef AddedPicture = ({String id, int width, int height});

/// A document in the engine (ADR-013). All calls are cheap and synchronous except [save],
/// [load], [loadBytes] and [serialize], which run as [AiocadJob]s.
///
/// Edits happen inside a transaction ([edit], or [begin]/[commit]); each commit is one undo
/// step. Reads see the pending state while a transaction is open.
class AiocadDocument implements Finalizable {
  AiocadDocument._(this._core, Pointer<ac_document> ptr) : _ptr = ptr {
    _finalizerFor(_core).attach(this, ptr.cast(), detach: this);
  }

  /// A new document with the settings entity and layer "0".
  factory AiocadDocument.create(AiocadCore core) {
    return using((arena) {
      final out = arena<Pointer<ac_document>>();
      core.check(core.raw.ac_document_create(out));
      return AiocadDocument._(core, out.value);
    });
  }

  /// Plan to Draft: a new document with the committed plan objects as ordinary drawing
  /// entities on the A-WALL, A-DOOR, A-GLAZ... layers, and everything else copied. Not dirty.
  AiocadDocument asDrawing() {
    return using((arena) {
      final out = arena<Pointer<ac_document>>();
      _core.check(_core.raw.ac_plan_as_drawing(_p, out, nullptr));
      return AiocadDocument._(_core, out.value);
    });
  }

  /// [sketch] as a new document: what is on it, without construction lines, dimensions and constraints.
  AiocadDocument sketchAsDrawing(int sketch) => using((arena) {
        final out = arena<Pointer<ac_document>>();
        _core.check(_core.raw.ac_sketch_as_drawing(_p, sketch, out));
        return AiocadDocument._(_core, out.value);
      });

  /// [ids] as a small document of their own, with all they need, to [paste] into this or another one. Which
  /// of them are in it, and how many can't be copied. Fails if that is all of them.
  ({AiocadDocument clip, List<int> objects, int left}) copy(List<int> ids) => using((arena) {
        final list = arena<Uint64>(ids.length + 1), objects = arena<Uint64>(ids.length + 1);
        final out = arena<Pointer<ac_document>>(), n = arena<Size>(), left = arena<Size>();
        for (var i = 0; i < ids.length; i++) {
          list[i] = ids[i];
        }
        _core.check(_raw.ac_clip_copy(_p, list, ids.length, out, objects, ids.length, n, left));
        return (
          clip: AiocadDocument._(_core, out.value),
          objects: List<int>.generate(n.value, (i) => objects[i]),
          left: left.value,
        );
      });

  /// Layers, blocks, dimension styles and fonts that nothing uses.
  List<int> get unused => _ids((out, capacity, count) => _raw.ac_document_unused(_p, out, capacity, count));

  /// Removes those of [ids] that are unused, blocks with what is in them. How many went.
  int purge(List<int> ids) => using((arena) {
        final list = arena<Uint64>(ids.length + 1), n = arena<Size>();
        for (var i = 0; i < ids.length; i++) {
          list[i] = ids[i];
        }
        _core.check(_raw.ac_edit_purge(_p, list, ids.length, n));
        return n.value;
      });

  /// Inside an edit: makes [block] (0: a new one called [name]) show what [from], read from the file
  /// [path], draws; [stamp] is the file's [AiocadCore.checksum]. The block.
  int link(int block, String name, String path, String stamp, AiocadDocument from) => using((arena) {
        final out = arena<Uint64>();
        Pointer<Char> text(String s) => s.toNativeUtf8(allocator: arena).cast();
        _core.check(_raw.ac_plan_link(_p, block, text(name), text(path), text(stamp), from._p, out));
        return out.value;
      });

  /// Inside an edit: linked drawing [block] no longer follows its file.
  void unlink(int block) => _core.check(_raw.ac_plan_unlink(_p, block));

  /// Loads a `.aiocad` file on the worker pool.
  static AiocadJob<AiocadDocument> load(AiocadCore core, String path) {
    final cPath = path.toNativeUtf8();
    try {
      return AiocadJob.start(core, (cb, out) => core.raw.ac_job_load(cPath.cast(), cb, nullptr, out), _takeDocument);
    } finally {
      calloc.free(cPath);
    }
  }

  /// Loads `.aiocad` bytes (e.g. read from an Android SAF or iOS document URI).
  static AiocadJob<AiocadDocument> loadBytes(AiocadCore core, Uint8List bytes) {
    final buf = calloc<Uint8>(bytes.isEmpty ? 1 : bytes.length);
    try {
      buf.asTypedList(bytes.length).setAll(0, bytes);
      return AiocadJob.start(
          core, (cb, out) => core.raw.ac_job_load_bytes(buf, bytes.length, cb, nullptr, out), _takeDocument);
    } finally {
      calloc.free(buf); // the engine copied the bytes
    }
  }

  /// Imports a DXF file on the worker pool. The document is new and not dirty; the report
  /// says what was converted, kept unshown and left out.
  static AiocadJob<DxfImport> importDxf(AiocadCore core, String path) {
    final cPath = path.toNativeUtf8();
    try {
      return AiocadJob.start(
          core, (cb, out) => core.raw.ac_job_import_dxf(cPath.cast(), cb, nullptr, out), _takeDxfImport);
    } finally {
      calloc.free(cPath);
    }
  }

  /// As [importDxf], from bytes (e.g. read from an Android SAF or iOS document URI).
  static AiocadJob<DxfImport> importDxfBytes(AiocadCore core, Uint8List bytes) {
    final buf = calloc<Uint8>(bytes.isEmpty ? 1 : bytes.length);
    try {
      buf.asTypedList(bytes.length).setAll(0, bytes);
      return AiocadJob.start(core,
          (cb, out) => core.raw.ac_job_import_dxf_bytes(buf, bytes.length, cb, nullptr, out), _takeDxfImport);
    } finally {
      calloc.free(buf); // the engine copied the bytes
    }
  }

  /// The PNG thumbnail saved in a .aiocad file, without loading it; empty if it has none.
  static AiocadJob<Uint8List> readThumbnail(AiocadCore core, String path) {
    final cPath = path.toNativeUtf8();
    try {
      return AiocadJob.start(core, (cb, out) => core.raw.ac_job_thumbnail(cPath.cast(), cb, nullptr, out), takeBytes);
    } finally {
      calloc.free(cPath);
    }
  }

  /// Measures how long a part of 30 features takes to rebuild on this device, and gives a part of
  /// about 200,000 triangles to orbit.
  static AiocadJob<({PartSpeed speed, AiocadDocument document})> measureSpeed(AiocadCore core) => AiocadJob.start(
        core,
        (cb, out) => core.raw.ac_job_measure_speed(cb, nullptr, out),
        (core, job) => (
          speed: PartSpeed.fromJson(core.readString((buf, cap, len) => core.raw.ac_job_report(job, buf, cap, len))),
          document: _takeDocument(core, job),
        ),
      );

  static DxfImport _takeDxfImport(AiocadCore core, Pointer<ac_job> job) {
    final report = _report(core, job);
    return (document: _takeDocument(core, job), report: report);
  }

  static DxfReport _report(AiocadCore core, Pointer<ac_job> job) =>
      DxfReport.fromJson(core.readString((buf, cap, len) => core.raw.ac_job_report(job, buf, cap, len)));

  static AiocadDocument _takeDocument(AiocadCore core, Pointer<ac_job> job) {
    return using((arena) {
      final out = arena<Pointer<ac_document>>();
      core.check(core.raw.ac_job_take_document(job, out));
      return AiocadDocument._(core, out.value);
    });
  }

  static final Map<AiocadCore, NativeFinalizer> _finalizers = {};
  static NativeFinalizer _finalizerFor(AiocadCore core) => _finalizers.putIfAbsent(
      core,
      () => NativeFinalizer(
          core.library.lookup<NativeFunction<Void Function(Pointer<Void>)>>('ac_document_destroy')));

  final AiocadCore _core;
  Pointer<ac_document> _ptr;
  late final _changes = _Events(
    this,
    (cb, token) => _raw.ac_document_add_listener(_p, cb, nullptr, token),
    (token) => _raw.ac_document_remove_listener(_ptr, token),
  );
  late final _builds = _Events(
    this,
    (cb, token) => _raw.ac_part_add_listener(_p, cb, nullptr, token),
    (token) => _raw.ac_part_remove_listener(_ptr, token),
  );

  AiocadCoreBindings get _raw => _core.raw;

  Pointer<ac_document> get _p {
    if (_ptr == nullptr) throw StateError('document disposed');
    return _ptr;
  }

  /// The native handle, for other engine objects (e.g. a viewport showing this document).
  Pointer<ac_document> get handle => _p;

  /// Releases the document now instead of when it is garbage collected. Running jobs keep
  /// their own reference.
  void dispose() {
    if (_ptr == nullptr) return;
    _changes.close();
    _builds.close();
    _finalizerFor(_core).detach(this);
    _raw.ac_document_destroy(_ptr);
    _ptr = nullptr;
  }

  bool get isDisposed => _ptr == nullptr;

  // ------------------------------------------------------------------ files

  /// Crash-safe save to a local path. Marks the document saved when the file is written.
  AiocadJob<void> save(String path) {
    final cPath = path.toNativeUtf8();
    try {
      return AiocadJob.start(core, (cb, out) => _raw.ac_job_save(_p, cPath.cast(), cb, nullptr, out), (_, _) {});
    } finally {
      calloc.free(cPath);
    }
  }

  /// Imports a DWG file (libdxfrw's DWG reader, ADR-005) on the worker pool. As [importDxf];
  /// what isn't modelled is left out rather than kept.
  static AiocadJob<DxfImport> importDwg(AiocadCore core, String path) {
    final cPath = path.toNativeUtf8();
    try {
      return AiocadJob.start(
          core, (cb, out) => core.raw.ac_job_import_dwg(cPath.cast(), cb, nullptr, out), _takeDxfImport);
    } finally {
      calloc.free(cPath);
    }
  }

  /// As [importDwg], from bytes.
  static AiocadJob<DxfImport> importDwgBytes(AiocadCore core, Uint8List bytes) {
    final buf = calloc<Uint8>(bytes.isEmpty ? 1 : bytes.length);
    try {
      buf.asTypedList(bytes.length).setAll(0, bytes);
      return AiocadJob.start(core,
          (cb, out) => core.raw.ac_job_import_dwg_bytes(buf, bytes.length, cb, nullptr, out), _takeDxfImport);
    } finally {
      calloc.free(buf); // the engine copied the bytes
    }
  }

  /// Writes the committed state as DXF to a local path (replaced atomically). [version] is a
  /// key of [dxfVersions]. Doesn't change the dirty state: a DXF isn't the document's file.
  /// Sheets become layouts; [title] is what `{document}` in a title block stands for.
  AiocadJob<DxfReport> exportDxf(String path, {String version = 'AC1027', String title = '', bool pictures = false}) {
    final cPath = path.toNativeUtf8();
    final cVersion = version.toNativeUtf8();
    final cTitle = title.toNativeUtf8();
    try {
      return AiocadJob.start(
          core,
          (cb, out) => _raw.ac_job_export_dxf(
              _p, cPath.cast(), cVersion.cast(), cTitle.cast(), pictures ? 1 : 0, cb, nullptr, out),
          _report);
    } finally {
      calloc.free(cPath);
      calloc.free(cVersion);
      calloc.free(cTitle);
    }
  }

  /// Experimental: writes the committed state as DWG (libdxfrw's DWG writer). [version] is a
  /// key of [dwgVersions]. As [exportDxf], except that data kept from a DXF file isn't written.
  AiocadJob<DxfReport> exportDwg(String path, {String version = 'AC1027'}) {
    final cPath = path.toNativeUtf8();
    final cVersion = version.toNativeUtf8();
    try {
      return AiocadJob.start(
          core, (cb, out) => _raw.ac_job_export_dwg(_p, cPath.cast(), cVersion.cast(), cb, nullptr, out), _report);
    } finally {
      calloc.free(cPath);
      calloc.free(cVersion);
    }
  }

  /// The document as `.aiocad` bytes, for destinations that aren't paths. Call [markSaved]
  /// with the token once the bytes are safely stored.
  AiocadJob<SerializedDocument> serialize() {
    return AiocadJob.start(core, (cb, out) => _raw.ac_job_serialize(_p, cb, nullptr, out), (core, job) {
      final r = takeBytesAndToken(core, job);
      return (bytes: r.bytes, saveToken: r.token);
    });
  }

  void markSaved(int saveToken) => _raw.ac_document_mark_saved(_p, saveToken);

  AiocadCore get core => _core;

  // ------------------------------------------------------------------ state

  /// Increments on every commit, undo and redo.
  int get revision => _raw.ac_document_revision(_p);

  /// Changes since the last save or load.
  bool get isDirty => _raw.ac_document_is_dirty(_p) != 0;
  set isDirty(bool dirty) => _raw.ac_document_set_dirty(_p, dirty ? 1 : 0);

  /// Revisions after each commit, undo and redo. Events arrive asynchronously.
  Stream<int> get changes => _changes.stream;

  /// The document's revision after each time its solids were rebuilt (see `DocumentParts`).
  Stream<int> get builds => _builds.stream;

  /// Entities changed after [revision], or null if the engine's change log no longer reaches
  /// back that far (treat everything as changed).
  List<int>? changedSince(int revision) {
    return using((arena) {
      final count = arena<Size>();
      final complete = arena<Int32>();
      _core.check(_raw.ac_document_changed_since(_p, revision, nullptr, 0, count, complete));
      if (complete.value == 0) return null;
      final n = count.value;
      final ids = arena<Uint64>(n == 0 ? 1 : n);
      _core.check(_raw.ac_document_changed_since(_p, revision, ids, n, count, complete));
      return List<int>.generate(count.value < n ? count.value : n, (i) => ids[i]);
    });
  }

  // ------------------------------------------------------------------ transactions

  void begin(String label) => _withString(label, (s) => _core.check(_raw.ac_document_begin(_p, s)));

  /// Validates and applies the open transaction. On failure nothing changes, the
  /// transaction is discarded and an [AiocadCoreException] is thrown.
  ///
  /// Constraints can refuse an edit: the status is then `AC_ERR_CONFLICT` or `AC_ERR_REDUNDANT`
  /// (see [strictRules]), and [conflicts] names the constraints involved.
  void commit() => _core.check(_raw.ac_document_commit(_p));

  /// [commit] on a worker thread, for edits with a lot of constrained geometry. Until it
  /// finishes, reads see the document as it was and edits fail. Cancelling discards the edit.
  AiocadJob<void> commitJob() =>
      AiocadJob.start(_core, (cb, out) => _raw.ac_job_commit(_p, cb, nullptr, out), (_, _) {});

  /// In the open transaction: refuse new constraints and driving dimensions that say nothing new.
  void strictRules() => _core.check(_raw.ac_document_strict_rules(_p));

  /// How many constraints the last edit removed, and dimensions it stopped from driving, because
  /// the geometry they were on went or changed (not counting ones deleted themselves).
  int get lostRules => using((arena) {
        final out = arena<Size>();
        _core.check(_raw.ac_document_lost_rules(_p, out));
        return out.value;
      });

  /// The constraints and dimensions named by the last commit that failed because of them.
  List<int> get conflicts => _ids((ids, n, count) => _raw.ac_document_conflicts(_p, ids, n, count));

  List<int> _ids(int Function(Pointer<Uint64> ids, int capacity, Pointer<Size> count) read) => using((arena) {
        final count = arena<Size>();
        _core.check(read(nullptr, 0, count));
        final n = count.value;
        final ids = arena<Uint64>(n == 0 ? 1 : n);
        _core.check(read(ids, n, count));
        return List<int>.generate(count.value < n ? count.value : n, (i) => ids[i]);
      });

  void abort() => _raw.ac_document_abort(_p);

  /// Runs [body] in a transaction named [label] and commits it; aborts if [body] throws.
  /// [strict]: see [strictRules]. [continues]: goes on with that edit ([lastEdit]) as one undo step,
  /// instead of being the next; an error if it isn't the last.
  R edit<R>(String label, R Function() body, {bool strict = false, int continues = 0}) {
    begin(label);
    final R result;
    try {
      if (continues != 0) _core.check(_raw.ac_document_continue_edit(_p, continues));
      if (strict) strictRules();
      result = body();
    } catch (_) {
      abort();
      rethrow;
    }
    commit();
    return result;
  }

  int createEntity(String type, {String? name}) {
    return using((arena) {
      final cType = type.toNativeUtf8(allocator: arena);
      final cName = name == null ? nullptr : name.toNativeUtf8(allocator: arena);
      final out = arena<Uint64>();
      _core.check(_raw.ac_document_create_entity(_p, cType.cast(), cName.cast(), out));
      return out.value;
    });
  }

  /// Adds a PNG or JPEG file's picture, for an `image` entity's `media`. It is no edit. Throws
  /// [AiocadCoreException] if it can't be read or is too large (32 MB, 40 million pixels).
  AddedPicture addPicture(Uint8List bytes) => using((arena) {
        final data = arena<Uint8>(bytes.isEmpty ? 1 : bytes.length);
        data.asTypedList(bytes.length).setAll(0, bytes);
        final id = arena<Uint8>(65), w = arena<Int32>(), h = arena<Int32>();
        _core.check(_raw.ac_document_add_picture(_p, data, bytes.length, id.cast(), 65, w, h));
        return (id: id.cast<Utf8>().toDartString(), width: w.value, height: h.value);
      });

  /// Keeps a TrueType or OpenType font in the document and returns its `font` entity; a text's
  /// `font` is that entity's `media`. In a transaction. Throws [AiocadCoreException] if it can't be
  /// read or is larger than 32 MB.
  int addFont(Uint8List bytes, String fileName) => using((arena) {
        final data = arena<Uint8>(bytes.isEmpty ? 1 : bytes.length);
        data.asTypedList(bytes.length).setAll(0, bytes);
        final id = arena<Uint64>();
        _core.check(_raw.ac_document_add_font(_p, data, bytes.length, fileName.toNativeUtf8(allocator: arena).cast(), id));
        return id.value;
      });

  /// The size of a picture in pixels, or null if the document doesn't have it.
  ({int width, int height})? pictureSize(String id) => using((arena) {
        final w = arena<Int32>(), h = arena<Int32>();
        final rc = _raw.ac_document_picture_size(_p, id.toNativeUtf8(allocator: arena).cast(), w, h);
        if (rc == AC_ERR_NOT_FOUND) return null;
        _core.check(rc);
        return (width: w.value, height: h.value);
      });

  void removeEntity(int id) => _core.check(_raw.ac_document_remove_entity(_p, id));
  void renameEntity(int id, String name) =>
      _withString(name, (s) => _core.check(_raw.ac_document_rename_entity(_p, id, s)));

  void setNumber(int id, String prop, double v) =>
      _withString(prop, (p) => _core.check(_raw.ac_document_set_number(_p, id, p, v)));
  void setInt(int id, String prop, int v) =>
      _withString(prop, (p) => _core.check(_raw.ac_document_set_int(_p, id, p, v)));
  void setBool(int id, String prop, bool v) =>
      _withString(prop, (p) => _core.check(_raw.ac_document_set_bool(_p, id, p, v ? 1 : 0)));
  void setString(int id, String prop, String v) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final s = v.toNativeUtf8(allocator: arena).cast<Char>();
        _core.check(_raw.ac_document_set_string(_p, id, p, s));
      });
  void setColour(int id, String prop, RgbaColour v) =>
      _withString(prop, (p) => _core.check(_raw.ac_document_set_colour(_p, id, p, v.rgba)));
  void setRef(int id, String prop, EntityRef v) =>
      _withString(prop, (p) => _core.check(_raw.ac_document_set_ref(_p, id, p, v.id)));
  void setPoint(int id, String prop, Point2 v) =>
      _withString(prop, (p) => _core.check(_raw.ac_document_set_point(_p, id, p, v.x, v.y)));
  void setPoints(int id, String prop, List<PointW> v) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final buf = arena<Double>(v.isEmpty ? 1 : v.length * 3);
        for (var i = 0; i < v.length; i++) {
          buf[3 * i] = v[i].x;
          buf[3 * i + 1] = v[i].y;
          buf[3 * i + 2] = v[i].w;
        }
        _core.check(_raw.ac_document_set_points(_p, id, p, buf, v.length));
      });
  void setNumbers(int id, String prop, List<double> v) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final buf = arena<Double>(v.isEmpty ? 1 : v.length);
        for (var i = 0; i < v.length; i++) {
          buf[i] = v[i];
        }
        _core.check(_raw.ac_document_set_numbers(_p, id, p, buf, v.length));
      });

  void setAnchors(int id, String prop, List<Anchor> v) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final t = v.join(' ').toNativeUtf8(allocator: arena).cast<Char>();
        _core.check(_raw.ac_document_set_anchors(_p, id, p, t));
      });

  void setShapes(int id, String prop, List<ShapeRef> v) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final t = jsonEncode(v).toNativeUtf8(allocator: arena).cast<Char>();
        _core.check(_raw.ac_document_set_shapes(_p, id, p, t));
      });

  void setStrings(int id, String prop, List<String> v) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final t = jsonEncode(v).toNativeUtf8(allocator: arena).cast<Char>();
        _core.check(_raw.ac_document_set_strings(_p, id, p, t));
      });

  void setRefs(int id, String prop, List<int> v) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final buf = arena<Uint64>(v.isEmpty ? 1 : v.length);
        for (var i = 0; i < v.length; i++) {
          buf[i] = v[i];
        }
        _core.check(_raw.ac_document_set_refs(_p, id, p, buf, v.length));
      });

  /// Binds a number property to an expression such as `wall_t / 2` (ADR-018), or unbinds it
  /// with `''`. The value is computed on commit. Throws [AiocadCoreException] on a syntax error.
  void setExpression(int id, String prop, String text) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final t = text.toNativeUtf8(allocator: arena).cast<Char>();
        _core.check(_raw.ac_document_set_expression(_p, id, p, t));
      });

  /// The expression bound to [prop], or `''`.
  String getExpression(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        return _core.readString((b, c, l) => _raw.ac_document_get_expression(_p, id, p, b, c, l));
      });

  /// Sets a property from a Dart value of the property's kind.
  void setValue(int id, String prop, Object value) {
    switch (value) {
      case double v:
        setNumber(id, prop, v);
      case int v when kindOf(id, prop) == ValueKind.number:
        setNumber(id, prop, v.toDouble());
      case int v:
        setInt(id, prop, v);
      case bool v:
        setBool(id, prop, v);
      case String v:
        setString(id, prop, v);
      case RgbaColour v:
        setColour(id, prop, v);
      case EntityRef v:
        setRef(id, prop, v);
      case Point2 v:
        setPoint(id, prop, v);
      case List<PointW> v:
        setPoints(id, prop, v);
      case List<Anchor> v:
        setAnchors(id, prop, v);
      case List<ShapeRef> v:
        setShapes(id, prop, v);
      case List<double> v:
        setNumbers(id, prop, v);
      case List<String> v:
        setStrings(id, prop, v);
      case List<int> v:
        setRefs(id, prop, v);
      default:
        throw ArgumentError.value(value, 'value', 'unsupported property value type');
    }
  }

  // ------------------------------------------------------------------ queries

  /// Ids of all entities, or of one [type], ascending.
  List<int> list([String? type]) {
    return using((arena) {
      final cType = type == null ? nullptr : type.toNativeUtf8(allocator: arena).cast<Char>();
      final count = arena<Size>();
      _core.check(_raw.ac_document_list(_p, cType, nullptr, 0, count));
      final n = count.value;
      final ids = arena<Uint64>(n == 0 ? 1 : n);
      _core.check(_raw.ac_document_list(_p, cType, ids, n, count));
      return List<int>.generate(count.value < n ? count.value : n, (i) => ids[i]);
    });
  }

  /// Entities of a type on a sketch or in a block, or with 0 in the drawing. A constraint is where
  /// the objects it joins are.
  List<int> listIn(String type, int space) {
    return using((arena) {
      final cType = type.toNativeUtf8(allocator: arena).cast<Char>();
      final count = arena<Size>();
      _core.check(_raw.ac_document_list_in(_p, cType, space, nullptr, 0, count));
      final n = count.value;
      final ids = arena<Uint64>(n == 0 ? 1 : n);
      _core.check(_raw.ac_document_list_in(_p, cType, space, ids, n, count));
      return List<int>.generate(count.value < n ? count.value : n, (i) => ids[i]);
    });
  }

  bool exists(int id) => _raw.ac_document_exists(_p, id) != 0;
  String entityType(int id) => _core.readString((b, c, l) => _raw.ac_document_entity_type(_p, id, b, c, l));
  String entityName(int id) => _core.readString((b, c, l) => _raw.ac_document_entity_name(_p, id, b, c, l));

  /// A dimension's text as drawn, and what it measures: mm, or degrees for an angular one (NaN
  /// if its points are degenerate).
  ({String text, double value}) dimensionText(int id) => using((arena) {
        final v = arena<Double>();
        final text = _core.readString((b, c, l) => _raw.ac_dimension_text(_p, id, b, c, l, v));
        return (text: text, value: v.value);
      });

  ValueKind kindOf(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final out = arena<Int32>();
        _core.check(_raw.ac_document_get_kind(_p, id, p, out));
        return ValueKind.values[out.value];
      });

  double getNumber(int id, String prop) => using((arena) {
        final out = arena<Double>();
        _core.check(_raw.ac_document_get_number(_p, id, prop.toNativeUtf8(allocator: arena).cast(), out));
        return out.value;
      });
  int getInt(int id, String prop) => using((arena) {
        final out = arena<Int64>();
        _core.check(_raw.ac_document_get_int(_p, id, prop.toNativeUtf8(allocator: arena).cast(), out));
        return out.value;
      });
  bool getBool(int id, String prop) => using((arena) {
        final out = arena<Int32>();
        _core.check(_raw.ac_document_get_bool(_p, id, prop.toNativeUtf8(allocator: arena).cast(), out));
        return out.value != 0;
      });
  String getString(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        return _core.readString((b, c, l) => _raw.ac_document_get_string(_p, id, p, b, c, l));
      });
  RgbaColour getColour(int id, String prop) => using((arena) {
        final out = arena<Uint32>();
        _core.check(_raw.ac_document_get_colour(_p, id, prop.toNativeUtf8(allocator: arena).cast(), out));
        return RgbaColour(out.value);
      });
  EntityRef getRef(int id, String prop) => using((arena) {
        final out = arena<Uint64>();
        _core.check(_raw.ac_document_get_ref(_p, id, prop.toNativeUtf8(allocator: arena).cast(), out));
        return EntityRef(out.value);
      });

  Point2 getPoint(int id, String prop) => using((arena) {
        final x = arena<Double>(), y = arena<Double>();
        _core.check(_raw.ac_document_get_point(_p, id, prop.toNativeUtf8(allocator: arena).cast(), x, y));
        return Point2(x.value, y.value);
      });
  List<PointW> getPoints(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final count = arena<Size>();
        _core.check(_raw.ac_document_get_points(_p, id, p, nullptr, 0, count));
        final n = count.value;
        final buf = arena<Double>(n == 0 ? 3 : n * 3);
        _core.check(_raw.ac_document_get_points(_p, id, p, buf, n, count));
        final m = count.value < n ? count.value : n;
        return List<PointW>.generate(m, (i) => PointW(buf[3 * i], buf[3 * i + 1], buf[3 * i + 2]));
      });
  List<double> getNumbers(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final count = arena<Size>();
        _core.check(_raw.ac_document_get_numbers(_p, id, p, nullptr, 0, count));
        final n = count.value;
        final buf = arena<Double>(n == 0 ? 1 : n);
        _core.check(_raw.ac_document_get_numbers(_p, id, p, buf, n, count));
        return List<double>.generate(count.value < n ? count.value : n, (i) => buf[i]);
      });

  List<Anchor> getAnchors(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        return Anchor.parseList(_core.readString((b, c, l) => _raw.ac_document_get_anchors(_p, id, p, b, c, l)));
      });

  List<ShapeRef> getShapes(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final t = _core.readString((b, c, l) => _raw.ac_document_get_shapes(_p, id, p, b, c, l));
        return [for (final s in jsonDecode(t) as List) ShapeRef.fromJson(s as Map<String, Object?>)];
      });

  List<String> getStrings(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final t = _core.readString((b, c, l) => _raw.ac_document_get_strings(_p, id, p, b, c, l));
        return (jsonDecode(t) as List).cast<String>();
      });

  List<int> getRefs(int id, String prop) => using((arena) {
        final p = prop.toNativeUtf8(allocator: arena).cast<Char>();
        final count = arena<Size>();
        _core.check(_raw.ac_document_get_refs(_p, id, p, nullptr, 0, count));
        final n = count.value;
        final buf = arena<Uint64>(n == 0 ? 1 : n);
        _core.check(_raw.ac_document_get_refs(_p, id, p, buf, n, count));
        return List<int>.generate(count.value < n ? count.value : n, (i) => buf[i]);
      });

  /// The value of any property as double, int, bool, String, [RgbaColour], [EntityRef],
  /// [Point2], `List<PointW>`, `List<double>`, `List<Anchor>`, `List<ShapeRef>`, `List<String>`
  /// or `List<int>` (refs).
  Object getValue(int id, String prop) => switch (kindOf(id, prop)) {
        ValueKind.number => getNumber(id, prop),
        ValueKind.integer => getInt(id, prop),
        ValueKind.boolean => getBool(id, prop),
        ValueKind.string => getString(id, prop),
        ValueKind.colour => getColour(id, prop),
        ValueKind.ref => getRef(id, prop),
        ValueKind.point => getPoint(id, prop),
        ValueKind.points => getPoints(id, prop),
        ValueKind.numbers => getNumbers(id, prop),
        ValueKind.anchors => getAnchors(id, prop),
        ValueKind.shapes => getShapes(id, prop),
        ValueKind.strings => getStrings(id, prop),
        ValueKind.refs => getRefs(id, prop),
      };

  // ------------------------------------------------------------------ undo

  bool get canUndo => _raw.ac_document_can_undo(_p) != 0;
  bool get canRedo => _raw.ac_document_can_redo(_p) != 0;
  String get undoLabel => _core.readString((b, c, l) => _raw.ac_document_undo_label(_p, b, c, l));
  String get redoLabel => _core.readString((b, c, l) => _raw.ac_document_redo_label(_p, b, c, l));
  void undo() => _core.check(_raw.ac_document_undo(_p));
  void redo() => _core.check(_raw.ac_document_redo(_p));

  /// What [undo] takes back, or 0. The same after what continues it or follows from it.
  int get lastEdit => _raw.ac_document_last_edit(_p);

  /// Undoes that edit for good: [redo] doesn't bring it back. An error if it isn't the last.
  void discardEdit(int edit) => _core.check(_raw.ac_document_discard_edit(_p, edit));

  void _withString(String s, void Function(Pointer<Char>) f) => using((arena) {
        f(s.toNativeUtf8(allocator: arena).cast());
      });
}

/// An engine callback as a stream, registered while someone listens.
final class _Events {
  _Events(this._doc, this._add, this._remove);
  final AiocadDocument _doc;
  final int Function(Pointer<NativeFunction<ac_document_callbackFunction>> cb, Pointer<Uint64> token) _add;
  final void Function(int token) _remove;

  late final _out = StreamController<int>.broadcast(onListen: _start, onCancel: _stop);
  NativeCallable<ac_document_callbackFunction>? _listener;
  int _token = 0;

  Stream<int> get stream => _out.stream;

  void _start() {
    if (_listener != null) return;
    final listener = NativeCallable<ac_document_callbackFunction>.listener((Pointer<Void> _, int revision) {
      if (!_out.isClosed) _out.add(revision);
    });
    using((arena) {
      final token = arena<Uint64>();
      final status = _add(listener.nativeFunction, token);
      if (status != AC_OK) {
        listener.close();
        throw AiocadCoreException(status, _doc.core.lastError);
      }
      _token = token.value;
    });
    _listener = listener;
  }

  void _stop() {
    final listener = _listener;
    if (listener == null) return;
    // Once removed the engine never calls it again, so closing is safe.
    if (!_doc.isDisposed) _remove(_token);
    listener.close();
    _listener = null;
  }

  /// Before the document goes.
  void close() {
    _stop();
    _out.close();
  }
}
