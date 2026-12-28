// swift-tools-version: 6.0
// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import PackageDescription

let package = Package(
    name: "xew_macos",
    platforms: [.macOS(.v13)],
    products: [
        .executable(name: "xew", targets: ["xew"]),
    ],
    targets: [
        .executableTarget(name: "xew"),
    ]
)
