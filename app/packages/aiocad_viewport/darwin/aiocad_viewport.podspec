# SPDX-License-Identifier: GPL-3.0-or-later
# CocoaPods fallback for apps built without Swift Package Manager (the default is
# darwin/aiocad_viewport/Package.swift). Build the engine first: tools/build_apple_framework.sh
Pod::Spec.new do |s|
  s.name             = 'aiocad_viewport'
  s.version          = '0.0.1'
  s.summary          = 'AIO-CAD engine bindings and 3D viewport.'
  s.description      = 'The AIO-CAD engine (AIOCADCore.xcframework) and its Flutter viewport texture.'
  s.homepage         = 'https://github.com/madhurmishra9/aio-cad'
  s.license          = { :type => 'GPL-3.0-or-later', :file => '../LICENSE' }
  s.author           = { 'AIO-CAD contributors' => 'https://github.com/madhurmishra9/aio-cad' }
  s.source           = { :path => '.' }
  s.source_files     = 'aiocad_viewport/Sources/aiocad_viewport/**/*.swift'
  s.resource_bundles = { 'aiocad_viewport_privacy' => ['aiocad_viewport/Sources/aiocad_viewport/PrivacyInfo.xcprivacy'] }
  s.vendored_frameworks = 'aiocad_viewport/AIOCADCore.xcframework'
  s.ios.dependency 'Flutter'
  s.osx.dependency 'FlutterMacOS'
  s.ios.deployment_target = '16.0'
  s.osx.deployment_target = '12.0'
  s.pod_target_xcconfig = { 'DEFINES_MODULE' => 'YES' }
  s.swift_version = '5.0'
end
