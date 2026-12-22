// swift-tools-version: 5.9
// SPDX-License-Identifier: GPL-3.0-or-later
// Shared iOS + macOS plugin package. AIOCADCore.xcframework (the engine) is built by
// tools/build_apple_framework.sh before `flutter build ios|macos`; it is not checked in.

import PackageDescription

let package = Package(
    name: "aiocad_viewport",
    platforms: [
        .iOS("16.0"),
        .macOS("12.0"),
    ],
    products: [
        .library(name: "aiocad-viewport", targets: ["aiocad_viewport"])
    ],
    dependencies: [
        .package(name: "FlutterFramework", path: "../FlutterFramework")
    ],
    targets: [
        .target(
            name: "aiocad_viewport",
            dependencies: [
                "AIOCADCore",
                .product(name: "FlutterFramework", package: "FlutterFramework"),
            ],
            resources: [
                .process("PrivacyInfo.xcprivacy")
            ]
        ),
        .binaryTarget(name: "AIOCADCore", path: "AIOCADCore.xcframework"),
    ]
)
