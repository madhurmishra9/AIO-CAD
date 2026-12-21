/// OmniCAD engine access for the Flutter app.
///
/// - [OmniCore]: synchronous FFI access to the C ABI in `bindings/omnicad_core.h`.
/// - [OmniViewport] / [OmniViewportController]: the native 3D viewport shown through a
///   Flutter [Texture] (ADR-006).
library;

export 'src/core.dart';
export 'src/viewport.dart';
