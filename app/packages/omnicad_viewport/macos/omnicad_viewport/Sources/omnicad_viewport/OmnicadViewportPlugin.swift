import FlutterMacOS

/// M0: the Metal/CVPixelBuffer viewport lands in M1. Until then every call answers
/// "unsupported" and the app shows the viewport as unavailable (docs/KNOWN_GAPS.md G1).
public class OmnicadViewportPlugin: NSObject, FlutterPlugin {
  public static func register(with registrar: FlutterPluginRegistrar) {
    let channel = FlutterMethodChannel(name: "dev.omnicad/viewport", binaryMessenger: registrar.messenger)
    registrar.addMethodCallDelegate(OmnicadViewportPlugin(), channel: channel)
  }

  public func handle(_ call: FlutterMethodCall, result: @escaping FlutterResult) {
    result(FlutterError(code: "unsupported",
                        message: "The 3D viewport is not implemented on this platform yet (M1).",
                        details: nil))
  }
}
