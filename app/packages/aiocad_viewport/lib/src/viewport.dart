// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:ffi' show AllocatorAlloc, Pointer, Uint32, Uint32Pointer, nullptr;

import 'package:ffi/ffi.dart' show using;
import 'dart:math' as math;

import 'package:flutter/gestures.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter/services.dart';

import 'core.dart';
import 'document.dart';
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
      if (_document != null) _applyDocument();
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
  }

  /// Orbit by a drag delta in logical pixels.
  void orbitBy(Offset delta) {
    if (_vp == nullptr) return;
    AiocadCore.instance!.raw.ac_viewport_orbit(_vp, -delta.dx * 0.4, delta.dy * 0.4);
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
    _document = doc;
    if (_vp != nullptr) _applyDocument();
  }

  void _applyDocument() {
    final core = AiocadCore.instance!;
    final doc = _document;
    core.check(core.raw.ac_viewport_set_document(_vp, doc == null || doc.isDisposed ? nullptr : doc.handle));
  }

  /// Frames all visible items ("zoom to fit").
  void fitAll() {
    if (_vp == nullptr) return;
    AiocadCore.instance!.check(AiocadCore.instance!.raw.ac_viewport_fit_all(_vp));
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
    _textureId = null;
    if (handle != null) {
      unawaited(_channel.invokeMethod<void>('dispose', {'handle': handle}));
    }
    super.dispose();
  }
}

/// Shows the engine's viewport. One-finger drag orbits, pinch or mouse wheel zooms.
class AiocadViewport extends StatefulWidget {
  const AiocadViewport({super.key, this.controller});

  /// Optional external controller (tests, toolbars). Created internally if null.
  final AiocadViewportController? controller;

  @override
  State<AiocadViewport> createState() => _AiocadViewportState();
}

class _AiocadViewportState extends State<AiocadViewport> {
  late AiocadViewportController _controller;
  bool _ownsController = false;
  double _lastScale = 1;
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
      return Semantics(
        label: '3D viewport. Drag to orbit, pinch to zoom.',
        child: Listener(
          onPointerSignal: (event) {
            if (event is PointerScrollEvent) {
              _controller.zoomBy(math.exp(event.scrollDelta.dy * 0.0015));
            }
          },
          child: GestureDetector(
            onScaleStart: (_) => _lastScale = 1,
            onScaleUpdate: (d) {
              if (d.pointerCount >= 2) {
                if (d.scale > 0) _controller.zoomBy(_lastScale / d.scale);
                _lastScale = d.scale;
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
