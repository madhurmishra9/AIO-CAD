// SPDX-License-Identifier: GPL-3.0-or-later
/// AIO-CAD engine access for the Flutter app.
///
/// - [AiocadCore]: synchronous FFI access to the C ABI in `bindings/aiocad_core.h`.
/// - [AiocadViewport] / [AiocadViewportController]: the native 3D viewport shown through a
///   Flutter [Texture] (ADR-006).
library;

export 'src/core.dart';
export 'src/viewport.dart';
