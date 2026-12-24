// SPDX-License-Identifier: GPL-3.0-or-later
// Documents the OS asks AIO-CAD to open (the document types in the app's Info.plist). On iOS, a
// file from Files or another app is copied into the app's temporary folder, as Import… does
// (KNOWN_GAPS G20), and Dart deletes the copy once read. On macOS a file opened from Finder is
// opened in place: the sandbox grants the app that file. Dart takes them through the
// `opened_files` channel.
import Foundation

#if os(iOS)
  import Flutter
  import UIKit
#else
  import AppKit
  import FlutterMacOS
#endif

private let openedChannelName = "io.github.madhurmishra9.aiocad/opened_files"

final class OpenedFiles: NSObject {
  private let channel: FlutterMethodChannel
  private var pending: [[String: Any]] = []  // main thread only
  private let copier = DispatchQueue(label: "io.github.madhurmishra9.aiocad.opened-files")

  private init(channel: FlutterMethodChannel) {
    self.channel = channel
    super.init()
  }

  static func register(with registrar: FlutterPluginRegistrar, messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: openedChannelName, binaryMessenger: messenger)
    let instance = OpenedFiles(channel: channel)
    // The handler keeps the instance alive as long as the engine (the registrar holds delegates
    // weakly).
    channel.setMethodCallHandler { call, result in
      if call.method == "take" {
        result(instance.pending)
        instance.pending.removeAll()
      } else {
        result(FlutterMethodNotImplemented)
      }
    }
    #if os(iOS)
      registrar.addSceneDelegate(instance)
    #else
      registrar.addApplicationDelegate(instance)
    #endif
  }

  private static func accepts(_ url: URL) -> Bool {
    let known = ["aiocad", "dxf", "dwg", "step", "stp", "iges", "igs", "stl", "obj"]  // as in Info.plist
    return url.isFileURL && known.contains(url.pathExtension.lowercased())
  }

  private func add(_ entry: [String: Any]) {
    pending.append(entry)
    channel.invokeMethod("available", arguments: nil)
  }

  #if os(iOS)
    /// Copies `url` (security scoped when opened in place, possibly not yet downloaded from
    /// iCloud) into the temporary folder, off the main thread.
    fileprivate func copyIn(_ url: URL) {
      copier.async {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        var entry: [String: Any] = ["name": url.lastPathComponent]
        var coordinatorError: NSError?
        var copyError: Error?
        NSFileCoordinator().coordinate(readingItemAt: url, options: .withoutChanges, error: &coordinatorError) {
          readable in
          do {
            let dir = FileManager.default.temporaryDirectory
              .appendingPathComponent("opened", isDirectory: true)
              .appendingPathComponent(UUID().uuidString, isDirectory: true)
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            let copy = dir.appendingPathComponent(url.lastPathComponent)
            try FileManager.default.copyItem(at: readable, to: copy)
            entry["path"] = copy.path
            entry["copy"] = true
          } catch {
            copyError = error
          }
        }
        if let error = coordinatorError ?? copyError {
          entry["error"] = error.localizedDescription
        }
        DispatchQueue.main.async { self.add(entry) }
      }
    }
  #endif
}

#if os(iOS)
  extension OpenedFiles: FlutterSceneLifeCycleDelegate {
    // A cold start by opening a document.
    @objc(scene:willConnectToSession:options:)
    func scene(
      _ scene: UIScene, willConnectTo session: UISceneSession, options connectionOptions: UIScene.ConnectionOptions?
    ) -> Bool {
      for context in connectionOptions?.urlContexts ?? [] where OpenedFiles.accepts(context.url) {
        copyIn(context.url)
      }
      return false  // other plugins may want the connection too
    }

    @objc(scene:openURLContexts:)
    func scene(_ scene: UIScene, openURLContexts URLContexts: Set<UIOpenURLContext>) -> Bool {
      var handled = false
      for context in URLContexts where OpenedFiles.accepts(context.url) {
        copyIn(context.url)
        handled = true
      }
      return handled
    }
  }
#else
  extension OpenedFiles: FlutterAppLifecycleDelegate {
    // `handleOpenURLs:` imports as handleOpen(_:), as `application:openURLs:` imports as
    // application(_:open:). The explicit selector turns a wrong name into a build error.
    @objc(handleOpenURLs:)
    func handleOpen(_ urls: [URL]) -> Bool {
      var handled = false
      for url in urls where OpenedFiles.accepts(url) {
        add(["path": url.path, "name": url.lastPathComponent, "copy": false])
        handled = true
      }
      return handled
    }
  }
#endif
