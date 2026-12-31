#!/bin/bash
# Local arm64 build. Pass a new directory under an existing, trusted parent.
set -euo pipefail
umask 077
unset CDPATH

fail() { printf '%s\n' "$*" >&2; exit 1; }
[[ $# == 1 && -n $1 ]] || fail "Usage: $0 NEW-OUTPUT-DIRECTORY"
[[ $(uname -s) == Darwin && $(uname -m) == arm64 ]] || fail "Run on Apple silicon with macOS 14 or newer."
[[ $(sw_vers -productVersion | cut -d. -f1) -ge 14 ]] || fail "Requires macOS 14 or newer."
command -v go >/dev/null || fail "Install the Go toolchain specified in engine/go.mod."
xcrun --sdk macosx --find swiftc >/dev/null || fail "Install Xcode or its Command Line Tools."

src=$(cd -P -- "$(dirname "$0")" && pwd)
out=$1
[[ $out == /* ]] || out="$PWD/$out"
mkdir -m 700 "$out" || fail "Choose a new output directory under an existing folder."
out=$(cd -P -- "$out" && pwd)
stage=$(mktemp -d "$out/.prokyon.XXXXXXXX")
# Remove only the private directory allocated by this invocation.
trap 'rm -rf -- "$stage"' EXIT

bundle="Prokyon Personal.app"
app="$stage/$bundle"
contents="$app/Contents"
resources="$contents/Resources"
helper="$contents/Helpers/prokyon-vault"
mkdir -p "$contents/MacOS" "$contents/Helpers" "$resources"
cp "$src/Info.plist" "$contents/Info.plist"
plutil -lint "$contents/Info.plist"
license="$src/../LICENSE"
[[ -f $license ]] || license="$src/../../LICENSE"
cp "$license" "$resources/LICENSE"

export MACOSX_DEPLOYMENT_TARGET=14.0
(
    cd "$src/engine"
    export CGO_ENABLED=0 GOOS=darwin GOARCH=arm64 GOWORK=off GOFLAGS=
    go build -tags without_openssl -mod=readonly -buildvcs=false -trimpath -o "$helper" .

    # List only dependencies selected by the helper's platform and build tags.
    go list -deps -tags without_openssl -mod=readonly -buildvcs=false \
        -f '{{with .Module}}{{if not .Main}}{{.Path}}{{"\t"}}{{.Version}}{{"\t"}}{{.Dir}}{{end}}{{end}}' . \
        | LC_ALL=C sort -u > "$stage/modules.tsv"
    go mod verify

    shopt -s nullglob nocaseglob
    notices() {
        local name=$1 version=$2 dir=$3 file found=no
        [[ -n $dir && -d $dir ]] || fail "Missing module source for $name."
        for file in "$dir"/LICENSE* "$dir"/NOTICE* "$dir"/COPYING*; do
            [[ -f $file ]] || continue
            printf '%s %s — %s\n\n' "$name" "$version" "${file##*/}"
            cat "$file"
            printf '\n\n'
            found=yes
        done
        [[ $found == yes ]] || fail "Missing license or notices for $name."
    }
    {
        notices Go "$(go env GOVERSION)" "$(go env GOROOT)"
        while IFS=$'\t' read -r module version dir; do
            [[ -n $module ]] || continue
            notices "$module" "$version" "$dir"
        done < "$stage/modules.tsv"
    } > "$resources/ThirdPartyNotices.txt"
)

xcrun --sdk macosx swiftc -parse-as-library -swift-version 5 -target arm64-apple-macosx14.0 \
    -O "$src"/app/*.swift -o "$contents/MacOS/ProkyonPersonal"

# Render each Retina and standard size from the same vector as the Linux app.
iconset="$stage/ProkyonPersonal.iconset"
mkdir "$iconset"
cat > "$stage/render.swift" <<'SWIFT'
import AppKit

let source = URL(fileURLWithPath: CommandLine.arguments[1])
let output = URL(fileURLWithPath: CommandLine.arguments[2], isDirectory: true)
guard let logo = NSImage(contentsOf: source), logo.isValid else {
    throw CocoaError(.fileReadCorruptFile)
}
logo.cacheMode = .never
for points in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let side = points * scale
        guard let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil,
                pixelsWide: side, pixelsHigh: side, bitsPerSample: 8,
                samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
              let context = NSGraphicsContext(bitmapImageRep: bitmap) else {
            throw CocoaError(.fileWriteUnknown)
        }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = context
        context.imageInterpolation = .high
        let rect = NSRect(x: 0, y: 0, width: CGFloat(side), height: CGFloat(side))
        logo.draw(in: rect, from: .zero, operation: .copy, fraction: 1)
        NSGraphicsContext.restoreGraphicsState()
        guard let png = bitmap.representation(using: .png, properties: [:]) else {
            throw CocoaError(.fileWriteUnknown)
        }
        let suffix = scale == 2 ? "@2x" : ""
        let name = "icon_\(points)x\(points)\(suffix).png"
        try png.write(to: output.appendingPathComponent(name))
    }
}
SWIFT
xcrun --sdk macosx swift "$stage/render.swift" "$src/../share/prokyon-personal.svg" "$iconset"
iconutil -c icns "$iconset" -o "$resources/ProkyonPersonal.icns"

# Sign nested code first. Ad hoc signatures are for local testing only.
codesign --force --sign - --options runtime --timestamp=none \
    --identifier org.lotorsec.prokyon.personal.vault "$helper"
codesign --force --sign - --options runtime --timestamp=none "$app"
codesign --verify --strict --verbose=2 "$helper"
codesign --verify --deep --strict --verbose=2 "$app"

mv -n "$app" "$out/"
[[ ! -e $app ]] || fail "An app already exists at the destination."
printf 'Local ad hoc build: %s/%s\n' "$out" "$bundle"
