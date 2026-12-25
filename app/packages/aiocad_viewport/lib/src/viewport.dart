// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:convert' show jsonDecode, jsonEncode;
import 'dart:ffi' as ffi show Size;
import 'dart:ffi' show AbiSpecificIntegerPointer, AllocatorAlloc, Double, DoublePointer, Pointer, PointerPointer, StructPointer, Uint32, Uint32Pointer, Uint64, Uint64Pointer, nullptr;

import 'package:ffi/ffi.dart' show StringUtf8Pointer, calloc, using;
import 'dart:math' as math;

import 'package:flutter/foundation.dart' show listEquals;
import 'package:flutter/gestures.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter/services.dart';

import 'core.dart';
import 'document.dart';
import 'job.dart';
import 'part.dart';
import 'sheet.dart';
import 'snap.dart';
import 'view2d.dart';
import 'aiocad_core_bindings.g.dart';

/// Controls one native viewport. Platform glue (Kotlin / GTK) owns the surface and texture;
/// camera input goes straight to the engine through FFI.
class AiocadViewportController extends ChangeNotifier {
  static const MethodChannel _channel = MethodChannel('io.github.madhurmishra9.aiocad/viewport');

  int? _textureId;
  int? _handle;
  Pointer<ac_viewport> _vp = nullptr;
  int _backend = AC_BACKEND_DEFAULT;
  String? _error;
  bool _creating = false;
  Size? _pixelSize; // size the engine currently renders at
  Size? _wantedSize; // latest size requested by layout (may change while creating)

  /// Texture to show, once created.
  int? get textureId => _textureId;

  /// Non-null when the viewport could not be created (e.g. unsupported platform).
  String? get error => _error;

  bool get isReady => _textureId != null;

  String get backendName => switch (_backend) {
        AC_BACKEND_OPENGL => 'OpenGL',
        AC_BACKEND_VULKAN => 'Vulkan',
        AC_BACKEND_METAL => 'Metal',
        _ => 'default',
      };

  /// Frames produced by the engine so far (0 before the first frame).
  int get frameCount => _vp == nullptr ? 0 : AiocadCore.instance!.raw.ac_viewport_frame_count(_vp);

  /// Size of the latest offscreen frame in physical pixels (desktop readback path), else null.
  Size? get frameSize {
    if (_vp == nullptr) return null;
    final core = AiocadCore.instance!;
    return using((arena) {
      final w = arena<Uint32>(), h = arena<Uint32>();
      if (core.raw.ac_viewport_frame_size(_vp, w, h) != AC_OK || w.value == 0) return null;
      return Size(w.value.toDouble(), h.value.toDouble());
    });
  }

  /// The view as it is now, as a PNG file. Throws [AiocadCoreException].
  Future<Uint8List> picture() {
    final core = AiocadCore.instance!;
    return using((arena) {
      final rgba = arena<Pointer<ac_bytes>>();
      final w = arena<Uint32>(), h = arena<Uint32>();
      core.check(core.raw.ac_viewport_picture(_vp, rgba, w, h));
      try {
        return AiocadJob.start(core, (cb, out) => core.raw.ac_job_encode_png(rgba.value, w.value, h.value, cb, nullptr, out), takeBytes)
            .result;
      } finally {
        core.raw.ac_bytes_destroy(rgba.value);
      }
    });
  }

  Future<void> ensureCreated(Size pixelSize) async {
    _wantedSize = pixelSize;
    if (_handle != null || _creating || _error != null) return;
    _creating = true;
    try {
      final core = AiocadCore.instance;
      if (core == null) {
        throw PlatformException(code: 'unsupported', message: '${AiocadCore.loadError}');
      }
      final result = await _channel.invokeMapMethod<String, Object?>('create', {
        'width': pixelSize.width.round(),
        'height': pixelSize.height.round(),
      });
      _textureId = result!['textureId']! as int;
      _handle = result['handle']! as int;
      _vp = Pointer<ac_viewport>.fromAddress(result['viewport']! as int);
      _backend = result['backend']! as int;
      _pixelSize = pixelSize;
      core.check(core.raw.ac_viewport_set_pixel_ratio(_vp, _pixelRatio));
      if (!_grid) core.check(core.raw.ac_viewport_set_grid(_vp, 0));
      if (_dimmed) core.check(core.raw.ac_viewport_set_dimmed(_vp, 1));
      if (_mode2d) core.check(core.raw.ac_viewport_set_mode_2d(_vp, 1));
      if (_planByLayer) _applyPlanColours();
      if (_document != null) _applyDocument();
      if (_mode2d) _followView();
      // Layout may have changed while the platform was creating the surface.
      final wanted = _wantedSize;
      if (wanted != null && wanted != pixelSize) await resize(wanted);
    } on PlatformException catch (e) {
      final message = e.message ?? '';
      _error = e.code == 'unsupported' || e.code == 'notImplemented'
          ? 'The 3D viewport is not available on this platform yet.'
          : message.contains('unavailable')
              ? message // e.g. "3D viewport unavailable: no Vulkan driver (instance)"
              : 'Viewport error: $message';
    } on MissingPluginException {
      _error = 'The 3D viewport is not available on this platform yet.';
    } finally {
      _creating = false;
      notifyListeners();
    }
  }

  Future<void> resize(Size pixelSize) async {
    _wantedSize = pixelSize;
    if (_handle == null || pixelSize == _pixelSize || pixelSize.isEmpty) return;
    _pixelSize = pixelSize;
    await _channel.invokeMethod<void>('resize', {
      'handle': _handle,
      'width': pixelSize.width.round(),
      'height': pixelSize.height.round(),
    });
    _mode2d ? _followView() : followCamera();
  }

  // ------------------------------------------------------------------ 2D (Draft mode)

  bool _mode2d = false;
  double _pixelRatio = 1;
  bool _grid = true;

  /// The plan view as last applied: predicted at once for pan and zoom, and read back from the
  /// engine after anything it computes itself (zoom to fit, resizing). Overlays (grips, snap
  /// markers) listen to it.
  final ValueNotifier<View2D> view2d = ValueNotifier(const View2D());

  /// Draft mode: an orthographic plan view with a grid. Off: the 3D orbit camera.
  bool get mode2d => _mode2d;
  set mode2d(bool on) {
    if (on == _mode2d) return;
    _mode2d = on;
    if (_vp != nullptr) {
      final core = AiocadCore.instance!;
      core.check(core.raw.ac_viewport_set_mode_2d(_vp, on ? 1 : 0));
      _followView();
    }
    notifyListeners();
  }

  int _sketch = 0;

  /// 2D: the sketch to show instead of the drawing, square to its plane, with the solids as it finds
  /// them faded behind (0: the drawing). [pick3d], [setShapes] and [camera] then go by the 2D view.
  int get sketch => _sketch;
  set sketch(int id) {
    if (id == _sketch) return;
    _sketch = id;
    if (id != 0) _sheet = 0;
    _applySketch();
    notifyListeners();
  }

  int _sheet = 0;
  int _assembly = 0;

  /// Shows an assembly's parts in 3D instead of the bodies (0). What is hit is then of its instances.
  int get assembly => _assembly;
  set assembly(int id) {
    if (id == _assembly) return;
    _assembly = id;
    _applyAssembly();
  }

  void _applyAssembly() {
    if (_vp == nullptr || _document == null) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_assembly(_vp, _assembly));
  }


  /// 2D: the sheet to show instead of the drawing (0: the drawing). World coordinates are then mm of
  /// its paper. A sketch ends it, and it ends a sketch.
  int get sheet => _sheet;
  set sheet(int id) {
    if (id == _sheet) return;
    _sheet = id;
    if (id != 0) _sketch = 0;
    _applySheet();
    notifyListeners();
  }

  int _floor = 0;
  bool _upToFloor = false;

  /// The floor the 2D view shows when it shows the drawing: a level, or 0 for the ground floor. A walk
  /// starts on it.
  int get floor => _floor;

  /// 3D leaves out the floors above [floor].
  bool get upToFloor => _upToFloor;

  void setFloor(int level, {bool? upTo}) {
    if (level == _floor && (upTo ?? _upToFloor) == _upToFloor) return;
    _floor = level;
    _upToFloor = upTo ?? _upToFloor;
    _applyFloor();
    notifyListeners();
  }

  void _applyFloor() {
    if (_vp == nullptr || _document == null) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_floor(_vp, _floor, _upToFloor ? 1 : 0));
    if (_mode2d) _followView();
  }

  bool _planByLayer = false;

  /// 3D shows plans in the colours of their layers, not of their materials.
  bool get planByLayer => _planByLayer;
  set planByLayer(bool on) {
    if (on == _planByLayer) return;
    _planByLayer = on;
    _applyPlanColours();
    notifyListeners();
  }

  void _applyPlanColours() {
    if (_vp == nullptr) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_plan_by_layer(_vp, _planByLayer ? 1 : 0));
  }

  void _applySheet() {
    if (_vp == nullptr || _document == null) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_sheet(_vp, _sheet));
    if (_mode2d) _followView();
  }

  /// The view of the sheet at a point of it, or 0.
  int viewAt(Point2 paper) {
    if (_vp == nullptr || _document == null) return 0;
    final core = AiocadCore.instance!;
    return using((arena) {
      final out = arena<Uint64>();
      core.check(core.raw.ac_viewport_view_at(_vp, paper.x, paper.y, out));
      return out.value;
    });
  }

  /// The corner, edge or round face of a part drawn nearest to a point of the sheet, within
  /// [tolerance] mm of paper, and the view it is in.
  SheetShape? sheetShapeAt(Point2 paper, double tolerance) {
    if (_vp == nullptr || _document == null) return null;
    final core = AiocadCore.instance!;
    final j = jsonDecode(core.readString((buf, cap, len) =>
        core.raw.ac_viewport_shape_at(_vp, paper.x, paper.y, tolerance, buf, cap, len))) as Map<String, Object?>?;
    if (j == null) return null;
    return SheetShape.fromJson(j);
  }

  /// Where the points of a dimension, leader or centre mark of the shown sheet are drawn now, on
  /// paper; empty if it isn't.
  List<Point2> drawnPoints(int entity) {
    if (_vp == nullptr || _document == null) return const [];
    final core = AiocadCore.instance!;
    return using((arena) {
      const most = 256;
      final xy = arena<Double>(2 * most);
      final n = arena<ffi.Size>();
      core.check(core.raw.ac_viewport_drawn_points(_vp, entity, xy, most, n));
      return [for (var i = 0; i < n.value && i < most; ++i) Point2(xy[2 * i], xy[2 * i + 1])];
    });
  }

  void _applySketch() {
    if (_vp == nullptr || _document == null) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_sketch(_vp, _sketch));
    if (_mode2d) _followView();
  }

  bool get grid => _grid;
  set grid(bool on) {
    if (on == _grid) return;
    _grid = on;
    if (_vp != nullptr) AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_grid(_vp, on ? 1 : 0));
    notifyListeners();
  }

  /// Device pixels per logical pixel (the widget sets it from MediaQuery).
  set pixelRatio(double ratio) {
    if (ratio == _pixelRatio || !(ratio > 0)) return;
    _pixelRatio = ratio;
    view2d.value = view2d.value.copyWith(pixelRatio: ratio);
    if (_vp != nullptr) AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_pixel_ratio(_vp, ratio));
  }

  /// What is shown follows a drag of `logicalDelta`; in 3D, at the depth the camera orbits.
  void pan(Offset logicalDelta) {
    if (_vp == nullptr || _walking || !logicalDelta.isFinite) return;
    AiocadCore.instance!.check(
        AiocadCore.instance!.raw.ac_viewport_pan(_vp, logicalDelta.dx * _pixelRatio, logicalDelta.dy * _pixelRatio));
    if (_mode2d) {
      view2d.value = view2d.value.panned(logicalDelta);
    } else {
      followCamera();
    }
  }

  /// Zooms (> 1: out), keeping what is under `logicalFocal` still.
  void zoomAt(double factor, Offset logicalFocal) {
    if (_vp == nullptr || _walking || !factor.isFinite || factor <= 0 || !logicalFocal.isFinite) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw
        .ac_viewport_zoom_at(_vp, factor, logicalFocal.dx * _pixelRatio, logicalFocal.dy * _pixelRatio));
    if (_mode2d) {
      view2d.value = view2d.value.zoomedAt(factor, logicalFocal);
    } else {
      followCamera();
    }
  }

  /// 2D: shows world point `centre` at the middle at `mmPerPixel` (device pixels).
  void setView2D(Point2 centre, double mmPerPixel) {
    if (_vp == nullptr) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_view_2d(_vp, centre.x, centre.y, mmPerPixel));
    view2d.value = view2d.value.copyWith(cx: centre.x, cy: centre.y, mmPerPixel: mmPerPixel);
  }

  /// Reads the engine's view (after zoom to fit, a resize or a mode change).
  View2D? readView2D() {
    if (_vp == nullptr) return null;
    final core = AiocadCore.instance!;
    return using((arena) {
      final v = arena<ac_view_2d>();
      if (core.raw.ac_viewport_get_view_2d(_vp, v) != AC_OK) return null;
      return View2D.fromNative(v.ref, _pixelRatio);
    });
  }

  int _followToken = 0;

  // The engine computes some views itself on its render thread: poll briefly until it settles.
  void _followView() {
    final token = ++_followToken;
    var last = -1, stable = 0;
    void poll(int left) {
      if (token != _followToken || _vp == nullptr) return;
      final v = readView2D();
      if (v != null) {
        if (v.seq != last) {
          last = v.seq;
          stable = 0;
          if (v != view2d.value) view2d.value = v;
        } else {
          ++stable;
        }
      }
      if (left > 0 && stable < 6) Timer(const Duration(milliseconds: 16), () => poll(left - 1));
    }

    poll(60);
  }

  /// The entity drawn nearest to `world` within `toleranceMm`, or 0. Entities on hidden or
  /// locked layers are skipped.
  int pick(Point2 world, double toleranceMm) {
    if (_vp == nullptr || _document == null) return 0;
    final core = AiocadCore.instance!;
    return using((arena) {
      final out = arena<Uint64>();
      core.check(core.raw.ac_viewport_pick(_vp, world.x, world.y, toleranceMm, out));
      return out.value;
    });
  }

  /// The entity under a logical point, within `radius` logical pixels.
  int pickAt(Offset logical, {double radius = 6}) {
    final v = view2d.value;
    return pick(v.screenToWorld(logical), radius * v.mmPerLogicalPixel);
  }

  /// Window selection (`crossing` false: entirely inside) or crossing selection (touching).
  List<int> pickBox(Point2 a, Point2 b, {required bool crossing}) {
    if (_vp == nullptr || _document == null) return const [];
    final core = AiocadCore.instance!;
    return using((arena) {
      final count = arena<ffi.Size>();
      core.check(core.raw.ac_viewport_pick_box(_vp, a.x, a.y, b.x, b.y, crossing ? 1 : 0, nullptr, 0, count));
      final n = count.value;
      if (n == 0) return const <int>[];
      final ids = arena<Uint64>(n);
      core.check(core.raw.ac_viewport_pick_box(_vp, a.x, a.y, b.x, b.y, crossing ? 1 : 0, ids, n, count));
      return [for (var i = 0; i < n; ++i) ids[i]];
    });
  }

  /// The object snap at `cursor` (world mm) within `aperture` (logical pixels). `from` (the
  /// previous point) enables perpendicular and tangent snaps; `gridMm` is the grid snap's step.
  Snap snap(Point2 cursor,
      {double aperture = 12, Set<SnapKind> kinds = SnapKind.defaults, Point2? from, double gridMm = 10}) {
    if (_vp == nullptr || _document == null) return Snap(cursor, null);
    final core = AiocadCore.instance!;
    return using((arena) {
      final out = arena<ac_snap>();
      core.check(core.raw.ac_viewport_snap(_vp, cursor.x, cursor.y, aperture * view2d.value.mmPerLogicalPixel,
          SnapKind.mask(kinds), from == null ? 0 : 1, from?.x ?? 0, from?.y ?? 0, gridMm, out));
      final r = out.ref;
      return Snap(Point2(r.x, r.y), SnapKind.fromBit(r.kind), r.id, r.id2);
    });
  }

  /// Highlights the selected entities (empty clears).
  void setSelection(Iterable<int> ids) {
    if (_vp == nullptr || _document == null) return;
    final list = ids.toList();
    final core = AiocadCore.instance!;
    final buf = calloc<Uint64>(list.isEmpty ? 1 : list.length);
    try {
      for (var i = 0; i < list.length; ++i) {
        buf[i] = list[i];
      }
      core.check(core.raw.ac_viewport_set_selection(_vp, list.isEmpty ? nullptr : buf, list.length));
    } finally {
      calloc.free(buf);
    }
  }

  Map<int, int> _tints = const {};

  /// Draws entities in other colours (0xRRGGBBAA by id; empty clears), until the next call.
  void setTints(Map<int, int> tints) {
    _tints = tints;
    if (_vp == nullptr || _document == null) return;
    final core = AiocadCore.instance!;
    using((arena) {
      final n = tints.length;
      final ids = arena<Uint64>(n == 0 ? 1 : n);
      final colours = arena<Uint32>(n == 0 ? 1 : n);
      var i = 0;
      tints.forEach((id, colour) {
        ids[i] = id;
        colours[i++] = colour;
      });
      core.check(core.raw.ac_viewport_set_tints(_vp, ids, colours, n));
    });
  }

  /// Highlights the entity under the pointer (0: none).
  void setHover(int id) {
    if (_vp == nullptr || _document == null) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_hover(_vp, id));
  }

  /// Orbit by a drag delta in logical pixels.
  void orbitBy(Offset delta) {
    if (_vp == nullptr) return;
    AiocadCore.instance!.raw.ac_viewport_orbit(_vp, -delta.dx * 0.4, delta.dy * 0.4);
    followCamera();
  }

  /// 3D: looks from this direction (degrees: yaw from +X anticlockwise, pitch up from level) and
  /// frames everything.
  void lookFrom(double yaw, double pitch) {
    if (_vp == nullptr) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_look_from(_vp, yaw, pitch));
    followCamera();
  }

  /// The 3D camera as last read, for overlays: see [followCamera].
  final ValueNotifier<Camera3D?> view3d = ValueNotifier(null);

  int _cameraToken = 0;

  /// Brings [view3d] up to date. The camera moves on the render thread, a moment after it is asked
  /// to, so this looks again until it stands still. Moving it calls this; so should whoever changes
  /// what is shown, as the first solid is framed.
  void followCamera() {
    if (_vp == nullptr) return;
    final token = ++_cameraToken;
    var stable = 0;
    void poll(int left) {
      if (token != _cameraToken || _vp == nullptr) return;
      final c = camera;
      if (c?.seq != view3d.value?.seq) {
        view3d.value = c;
        stable = 0;
      } else {
        ++stable;
      }
      if (left > 0 && stable < 8) Timer(const Duration(milliseconds: 16), () => poll(left - 1));
    }

    poll(60);
  }

  /// The 3D camera, or null before there is a viewport.
  Camera3D? get camera {
    if (_vp == nullptr) return null;
    final core = AiocadCore.instance!;
    return using((arena) {
      final c = arena<ac_camera>();
      core.check(core.raw.ac_viewport_get_camera(_vp, c));
      return Camera3D.fromNative(c.ref, _pixelRatio);
    });
  }

  /// 3D: what is at a logical point. Visible edges and curves within `radius` logical pixels come
  /// first, then faces and areas from front to back.
  List<ShapeHit> pick3d(Offset logical, {double radius = 8}) {
    if (_vp == nullptr || _document == null || !logical.isFinite) return const [];
    final core = AiocadCore.instance!;
    return ShapeHit.parse(core.readString((buf, cap, len) => core.raw.ac_viewport_pick_3d(
        _vp, logical.dx * _pixelRatio, logical.dy * _pixelRatio, radius * _pixelRatio, buf, cap, len)));
  }

  List<ShapeRef> _selectedShapes = const [], _hoveredShapes = const [];

  /// 3D: highlights faces, edges, areas and curves, or whole bodies and sketches (kinds `body`
  /// and `sketch`), until the next call.
  void setShapes({List<ShapeRef> selected = const [], List<ShapeRef> hovered = const []}) {
    if (listEquals(selected, _selectedShapes) && listEquals(hovered, _hoveredShapes)) return;
    _selectedShapes = selected;
    _hoveredShapes = hovered;
    _applyShapes();
  }

  void _applyShapes() {
    if (_vp == nullptr || _document == null) return;
    final core = AiocadCore.instance!;
    using((arena) {
      core.check(core.raw.ac_viewport_set_shapes(
          _vp,
          jsonEncode(_selectedShapes).toNativeUtf8(allocator: arena).cast(),
          jsonEncode(_hoveredShapes).toNativeUtf8(allocator: arena).cast()));
    });
  }

  bool _dimmed = false;

  /// 3D: solids fade, as they are out of date.
  bool get dimmed => _dimmed;
  set dimmed(bool on) {
    if (on == _dimmed) return;
    _dimmed = on;
    if (_vp != nullptr) AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_dimmed(_vp, on ? 1 : 0));
  }

  bool _walking = false;

  /// Walking through the plan's 3D preview: the eye at 1.6 m, sliding along
  /// walls. While walking, a one-finger drag looks around.
  bool get walking => _walking;

  /// Starts walking in the largest room (or in front of the building).
  void beginWalk() {
    if (_vp == nullptr || _document == null || _walking) return;
    AiocadCore.instance!
        .check(AiocadCore.instance!.raw.ac_viewport_walk_begin(_vp));
    _walking = true;
    notifyListeners();
  }

  /// Moves [forward] and [right] mm relative to the way the walker faces,
  /// then turns by [turn] degrees (anticlockwise) and looks up by [look].
  void walk(double forward, double right, {double turn = 0, double look = 0}) {
    if (_vp == nullptr || !_walking) return;
    if (!forward.isFinite || !right.isFinite || !turn.isFinite) return;
    if (!look.isFinite) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw
        .ac_viewport_walk(_vp, forward, right, turn, look));
  }

  /// Back to orbiting.
  void endWalk() {
    if (!_walking) return;
    _walking = false;
    if (_vp != nullptr) {
      AiocadCore.instance!
          .check(AiocadCore.instance!.raw.ac_viewport_walk_end(_vp));
    }
    notifyListeners();
  }

  /// Where the walker is (null when not walking).
  WalkState? get walkState {
    if (_vp == nullptr || !_walking) return null;
    final core = AiocadCore.instance!;
    return using((arena) {
      final w = arena<ac_walk>();
      core.check(core.raw.ac_viewport_get_walk(_vp, w));
      if (w.ref.active == 0) return null;
      return WalkState(Point2(w.ref.x, w.ref.y), w.ref.z, w.ref.yaw_deg,
          w.ref.pitch_deg);
    });
  }

  /// factor > 1 moves the camera away.
  void zoomBy(double factor) {
    if (_vp == nullptr || !factor.isFinite || factor <= 0) return;
    AiocadCore.instance!.raw.ac_viewport_zoom(_vp, factor);
  }

  AiocadDocument? _document;

  /// The document shown (null: none). The viewport follows its edits, undo and redo by itself
  /// and frames it once meshed. May be called before the viewport exists.
  AiocadDocument? get document => _document;
  set document(AiocadDocument? doc) {
    if (identical(doc, _document)) return;
    if (_walking) endWalk();
    _document = doc;
    if (_vp != nullptr) _applyDocument();
  }

  void _applyDocument() {
    final core = AiocadCore.instance!;
    final doc = _document;
    core.check(core.raw.ac_viewport_set_document(_vp, doc == null || doc.isDisposed ? nullptr : doc.handle));
    if (_floor != 0 || _upToFloor) _applyFloor();
    if (_sketch != 0) _applySketch();
    if (_sheet != 0) _applySheet();
    if (_assembly != 0) _applyAssembly();
    if (_tints.isNotEmpty) setTints(_tints);
    if (_selectedShapes.isNotEmpty || _hoveredShapes.isNotEmpty) _applyShapes();
    if (_mode2d) _followView(); // framed once drawn
  }

  /// Frames all visible items ("zoom to fit").
  void fitAll() {
    if (_vp == nullptr) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_fit_all(_vp));
    _mode2d ? _followView() : followCamera();
  }

  /// M0 test scene: one box (detaches the document).
  void setBox(double w, double h, double d) {
    if (_vp == nullptr) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_set_box(_vp, w, h, d));
  }

  @override
  void dispose() {
    final handle = _handle;
    _handle = null;
    _vp = nullptr;
    ++_followToken;
    ++_cameraToken;
    view2d.dispose();
    view3d.dispose();
    _textureId = null;
    if (handle != null) {
      unawaited(_channel.invokeMethod<void>('dispose', {'handle': handle}));
    }
    super.dispose();
  }
}

/// The walker in the plan's 3D preview: eye position (mm), the way it faces
/// (degrees from +X, anticlockwise) and how far it looks up.
class WalkState {
  const WalkState(this.position, this.eyeHeight, this.yaw, this.pitch);
  final Point2 position;
  final double eyeHeight, yaw, pitch;
}

/// Shows the engine's viewport. Two fingers, or the middle or right mouse button, pan; pinch or
/// the wheel zooms about the pointer. One finger or the left button orbits in 3D, and pans in 2D
/// (Draft mode).
class AiocadViewport extends StatefulWidget {
  const AiocadViewport({super.key, this.controller, this.oneFingerPans = true, this.onGrab, this.onDrag, this.onDrop});

  /// Optional external controller (tests, toolbars). Created internally if null.
  final AiocadViewportController? controller;

  /// 2D: whether a one-finger (or left-button) drag pans. Off while a Draft tool uses the
  /// drag to place points; two fingers still pan and zoom.
  final bool oneFingerPans;

  /// 3D: whether a one-finger (or left-button) drag that starts at a point is to move what is there
  /// instead of orbiting. [onDrag] is then called with where it is, and [onDrop] once it is over:
  /// [kept] is false if a second finger turned it into something else.
  final bool Function(Offset at)? onGrab;
  final void Function(Offset at)? onDrag;
  final void Function({required bool kept})? onDrop;

  @override
  State<AiocadViewport> createState() => _AiocadViewportState();
}

class _AiocadViewportState extends State<AiocadViewport> {
  late AiocadViewportController _controller;
  bool _ownsController = false;
  double _lastScale = 1;
  Offset _down = Offset.zero;
  bool _grabbed = false;
  Timer? _resizeDebounce;

  @override
  void initState() {
    super.initState();
    _controller = widget.controller ?? AiocadViewportController();
    _ownsController = widget.controller == null;
    _controller.addListener(_onChanged);
  }

  void _onChanged() => setState(() {});

  @override
  void dispose() {
    _resizeDebounce?.cancel();
    _controller.removeListener(_onChanged);
    if (_ownsController) _controller.dispose();
    super.dispose();
  }

  void _layout(Size logical) {
    final dpr = MediaQuery.devicePixelRatioOf(context);
    _controller.pixelRatio = dpr;
    final px = Size((logical.width * dpr).clamp(1, 8192), (logical.height * dpr).clamp(1, 8192));
    if (!_controller.isReady) {
      unawaited(_controller.ensureCreated(px));
    } else {
      _resizeDebounce?.cancel();
      _resizeDebounce = Timer(const Duration(milliseconds: 60), () => unawaited(_controller.resize(px)));
    }
  }

  @override
  Widget build(BuildContext context) {
    final error = _controller.error;
    if (error != null) {
      return Semantics(
        label: '3D viewport unavailable',
        child: Center(
          child: Padding(
            padding: const EdgeInsets.all(24),
            child: Text(error, textAlign: TextAlign.center),
          ),
        ),
      );
    }
    return LayoutBuilder(builder: (context, constraints) {
      final size = constraints.biggest;
      if (size.isFinite && !size.isEmpty) {
        WidgetsBinding.instance.addPostFrameCallback((_) {
          if (mounted) _layout(size);
        });
      }
      final id = _controller.textureId;
      final flat = _controller.mode2d;
      return Semantics(
        label: flat ? 'Drawing. Drag to pan, pinch to zoom.' : '3D viewport. Drag to orbit, pinch to zoom, tap to select.',
        child: Listener(
          onPointerSignal: (event) {
            if (event is PointerScrollEvent) {
              final f = math.exp(event.scrollDelta.dy * 0.0015);
              if (_controller.walking) {
                _controller.walk(-event.scrollDelta.dy * 2, 0); // wheel steps
              } else {
                _controller.zoomAt(f, event.localPosition);
              }
            }
          },
          onPointerDown: (event) => _down = event.localPosition,
          onPointerMove: (event) {
            // Middle- or right-button drags pan (desktop habit).
            if ((event.buttons & (kMiddleMouseButton | kSecondaryMouseButton)) != 0) {
              _controller.pan(event.delta);
            }
          },
          child: GestureDetector(
            onScaleStart: (d) {
              _lastScale = 1;
              // Where it was put down: by now it has moved a little.
              _grabbed = !flat && !_controller.walking && d.pointerCount == 1 && (widget.onGrab?.call(_down) ?? false);
            },
            onScaleEnd: (d) {
              if (!_grabbed) return;
              _grabbed = false;
              widget.onDrop?.call(kept: d.pointerCount == 0);
            },
            onScaleUpdate: (d) {
              if (_grabbed) return widget.onDrag?.call(d.localFocalPoint);
              if (d.pointerCount > 2) return; // three fingers undo and redo
              if (flat) {
                if (d.pointerCount >= 2 && d.scale > 0) {
                  _controller.zoomAt(_lastScale / d.scale, d.localFocalPoint);
                  _lastScale = d.scale;
                }
                if (d.pointerCount >= 2 || widget.oneFingerPans) _controller.pan(d.focalPointDelta);
              } else if (_controller.walking) {
                // Drag to look: a drag to the right turns right, up looks up.
                _controller.walk(0, 0,
                    turn: -d.focalPointDelta.dx * 0.25,
                    look: -d.focalPointDelta.dy * 0.25);
              } else if (d.pointerCount >= 2) {
                if (d.scale > 0) {
                  _controller.zoomAt(_lastScale / d.scale, d.localFocalPoint);
                  _lastScale = d.scale;
                }
                _controller.pan(d.focalPointDelta);
              } else {
                _controller.orbitBy(d.focalPointDelta);
              }
            },
            child: id == null
                ? const SizedBox.expand()
                : Texture(textureId: id, filterQuality: FilterQuality.none),
          ),
        ),
      );
    });
  }
}
