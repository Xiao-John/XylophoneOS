#!/bin/sh
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
package="$root/tools/xew_macos"
swift build --package-path "$package" --configuration release >&2
binary=$(swift build --package-path "$package" --configuration release --show-bin-path)/xew
codesign --force --sign - --entitlements "$package/xew.entitlements" "$binary"
codesign --verify --strict "$binary"
printf '%s\n' "$binary"
