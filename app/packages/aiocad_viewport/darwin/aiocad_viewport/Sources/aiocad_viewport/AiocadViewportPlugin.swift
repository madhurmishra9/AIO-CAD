// SPDX-License-Identifier: GPL-3.0-or-later
// iOS + macOS glue for the AIO-CAD viewport (ADR-006). The engine renders offscreen with Metal,
// and each new frame is copied into a CVPixelBuffer that Flutter samples as a texture. Rendering
// straight into the pixel buffer (zero copy) is an M8 item (docs/KNOWN_GAPS.md).
import AIOCADCore
import Accelerate
import CoreVideo
import Foundation

#if os(iOS)
  import Flutter
#else
  import FlutterMacOS
#endif

private let channelName = "io.github.madhurmishra9.aiocad/viewport"
private let maxSide: Int64 = 16384

/// Where a viewport's frame notifications go. Lives until the viewport is destroyed.
private final class FrameTarget {
  weak var registry: FlutterTextureRegistry?
  var textureId: Int64 = 0
  init(registry: FlutterTextureRegistry) { self.registry = registry }
}

/// Called on the engine's render thread; Flutter is told on the main thread.
private let onEngineFrame: ac_frame_callback = { user, _ in
  guard let user = user else { return }
  let target = Unmanaged<FrameTarget>.fromOpaque(user).takeUnretainedValue()
  DispatchQueue.main.async {
    target.registry?.textureFrameAvailable(target.textureId)
  }
}

/// One viewport's texture. Flutter calls copyPixelBuffer on its raster thread.
private final class ViewportTexture: NSObject, FlutterTexture {
  private let lock = NSLock()
  private var viewport: OpaquePointer?
  private var rgba = [UInt8]()
  private var pool: CVPixelBufferPool?
  private var poolWidth = 0
  private var poolHeight = 0

  func attach(_ vp: OpaquePointer?) {
    lock.lock()
    viewport = vp
    lock.unlock()
  }

  func copyPixelBuffer() -> Unmanaged<CVPixelBuffer>? {
    lock.lock()
    defer { lock.unlock() }
    guard let vp = viewport else { return nil }
    var w: UInt32 = 0
    var h: UInt32 = 0
    var rc: Int32 = -1
    for _ in 0..<2 where rc != 0 {  // a resize can race us once
      _ = ac_viewport_frame_size(vp, &w, &h)
      if w == 0 || h == 0 { return nil }  // no frame yet
      let size = Int(w) * Int(h) * 4
      if rgba.count < size { rgba = [UInt8](repeating: 0, count: size) }
      rc = rgba.withUnsafeMutableBufferPointer { ac_viewport_copy_rgba(vp, $0.baseAddress, size, &w, &h) }
    }
    guard rc == 0, let buffer = makeBuffer(width: Int(w), height: Int(h)) else { return nil }

    CVPixelBufferLockBaseAddress(buffer, [])
    defer { CVPixelBufferUnlockBaseAddress(buffer, []) }
    let width = vImagePixelCount(w)
    let height = vImagePixelCount(h)
    rgba.withUnsafeMutableBytes { src in
      var from = vImage_Buffer(data: src.baseAddress, height: height, width: width, rowBytes: Int(w) * 4)
      var to = vImage_Buffer(data: CVPixelBufferGetBaseAddress(buffer), height: height, width: width,
                             rowBytes: CVPixelBufferGetBytesPerRow(buffer))
      let rgbaToBgra: [UInt8] = [2, 1, 0, 3]
      _ = vImagePermuteChannels_ARGB8888(&from, &to, rgbaToBgra, vImage_Flags(kvImageNoFlags))
    }
    return Unmanaged.passRetained(buffer)
  }

  private func makeBuffer(width: Int, height: Int) -> CVPixelBuffer? {
    if pool == nil || poolWidth != width || poolHeight != height {
      let attributes: [String: Any] = [
        kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
        kCVPixelBufferWidthKey as String: width,
        kCVPixelBufferHeightKey as String: height,
        kCVPixelBufferIOSurfacePropertiesKey as String: [String: Any](),
        kCVPixelBufferMetalCompatibilityKey as String: true,
      ]
      var created: CVPixelBufferPool?
      CVPixelBufferPoolCreate(kCFAllocatorDefault, nil, attributes as CFDictionary, &created)
      pool = created
      poolWidth = width
      poolHeight = height
    }
    guard let pool = pool else { return nil }
    var buffer: CVPixelBuffer?
    CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &buffer)
    return buffer
  }
}

private final class Instance {
  let viewport: OpaquePointer
  let texture: ViewportTexture
  let target: FrameTarget
  let textureId: Int64

  init(viewport: OpaquePointer, texture: ViewportTexture, target: FrameTarget, textureId: Int64) {
    self.viewport = viewport
    self.texture = texture
    self.target = target
    self.textureId = textureId
  }
}

public final class AiocadViewportPlugin: NSObject, FlutterPlugin {
  private let registry: FlutterTextureRegistry
  private var instances: [Int64: Instance] = [:]
  private var nextHandle: Int64 = 1

  init(registry: FlutterTextureRegistry) {
    self.registry = registry
  }

  public static func register(with registrar: FlutterPluginRegistrar) {
    #if os(iOS)
      let messenger = registrar.messenger()
      let textures = registrar.textures()
    #else
      let messenger = registrar.messenger
      let textures = registrar.textures
    #endif
    let channel = FlutterMethodChannel(name: channelName, binaryMessenger: messenger)
    registrar.addMethodCallDelegate(AiocadViewportPlugin(registry: textures), channel: channel)
    OpenedFiles.register(with: registrar, messenger: messenger)
  }

  public func detachFromEngine(for registrar: FlutterPluginRegistrar) {
    for handle in Array(instances.keys) { _ = dispose(handle: handle) }
  }

  public func handle(_ call: FlutterMethodCall, result: @escaping FlutterResult) {
    let args = call.arguments as? [String: Any] ?? [:]
    switch call.method {
    case "create": result(create(args))
    case "resize": result(resize(args))
    case "dispose": result(dispose(handle: Self.int(args, "handle")))
    default: result(FlutterMethodNotImplemented)
    }
  }

  private static func int(_ args: [String: Any], _ key: String) -> Int64 {
    (args[key] as? NSNumber)?.int64Value ?? 0
  }

  private static func badSize(_ w: Int64, _ h: Int64) -> Bool {
    w <= 0 || h <= 0 || w > maxSide || h > maxSide
  }

  private static func engineError() -> FlutterError {
    FlutterError(code: "engine", message: String(cString: ac_last_error()), details: nil)
  }

  private func create(_ args: [String: Any]) -> Any? {
    let w = Self.int(args, "width")
    let h = Self.int(args, "height")
    if Self.badSize(w, h) {
      return FlutterError(code: "bad_args", message: "width/height out of range", details: nil)
    }
    let target = FrameTarget(registry: registry)
    var desc = ac_viewport_desc()
    desc.backend = Int32(AC_BACKEND_DEFAULT)
    desc.width = UInt32(w)
    desc.height = UInt32(h)
    desc.on_frame = onEngineFrame
    desc.user_data = Unmanaged.passUnretained(target).toOpaque()
    var created: OpaquePointer?
    guard ac_viewport_create(&desc, &created) == Int32(AC_OK), let vp = created else {
      return Self.engineError()
    }
    let texture = ViewportTexture()
    texture.attach(vp)
    // Frame notifications are delivered on this (main) thread, so they see the id.
    target.textureId = registry.register(texture)
    let handle = nextHandle
    nextHandle += 1
    instances[handle] = Instance(viewport: vp, texture: texture, target: target, textureId: target.textureId)
    _ = ac_viewport_request_frame(vp)
    return [
      "textureId": target.textureId,
      "handle": handle,
      "viewport": Int64(Int(bitPattern: vp)),
      "backend": Int64(ac_viewport_backend(vp)),
    ] as [String: Any]
  }

  private func resize(_ args: [String: Any]) -> Any? {
    guard let inst = instances[Self.int(args, "handle")] else {
      return FlutterError(code: "bad_args", message: "unknown handle", details: nil)
    }
    let w = Self.int(args, "width")
    let h = Self.int(args, "height")
    if Self.badSize(w, h) {
      return FlutterError(code: "bad_args", message: "width/height out of range", details: nil)
    }
    if ac_viewport_resize(inst.viewport, UInt32(w), UInt32(h)) != Int32(AC_OK) {
      return Self.engineError()
    }
    return nil
  }

  private func dispose(handle: Int64) -> Any? {
    guard let inst = instances.removeValue(forKey: handle) else {
      return FlutterError(code: "bad_args", message: "unknown handle", details: nil)
    }
    registry.unregisterTexture(inst.textureId)
    inst.texture.attach(nil)
    ac_viewport_destroy(inst.viewport)  // joins the render thread: no more frame callbacks
    inst.target.registry = nil  // notifications still queued on the main thread become no-ops
    return nil
  }
}
