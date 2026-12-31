#!/usr/bin/env bash
# Linux host -> native x64 GUI, embedded per-user MSI and offline setup EXE.
set -euo pipefail
umask 077
unset CDPATH
src=$(cd -P -- "$(dirname -- "$0")" && pwd)
out=${1:-"$src/../build/windows"}
mkdir -p -- "$out"
out=$(cd -P -- "$out" && pwd)
work=$(mktemp -d "$out/.build-XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

# Optionally reuse locally unpacked tools. No machine-wide installation.
cache="$src/../build/mac-port"
if [[ -x "$cache/go/bin/go" ]]; then
    export PATH="$cache/go/bin:$PATH"
    export GOPATH="${GOPATH:-$cache/gopath}" GOCACHE="${GOCACHE:-$cache/gocache}"
fi
msi=${MSITOOLS_ROOT:-"$src/../build/windows/toolchain/usr"}
if [[ -x "$msi/bin/wixl" ]]; then
    export PATH="$msi/bin:$PATH" LD_LIBRARY_PATH="$msi/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
export GOWORK=off GOFLAGS= CGO_ENABLED=0 LC_ALL=C
unset GOOS GOARCH
for cmd in go magick llvm-windres wixl msiinfo msiextract sha256sum python3; do
    command -v "$cmd" >/dev/null || { echo "Missing build tool: $cmd" >&2; exit 1; }
done
cd "$src"
go test -count=1 -mod=readonly ./internal/... ./setup
(cd engine && go test -count=1 -mod=readonly -short ./...)
go mod verify

# Generate resources and embed files only in this build's private staging tree.
mkdir -p "$work"/{app,setup,engine,internal/desktop}
cp go.mod go.sum packaging/* "$work/"
cp app/*.go "$work/app/"
cp setup/*.go "$work/setup/"
cp internal/desktop/*.go "$work/internal/desktop/"
cp engine/*.go engine/go.mod engine/go.sum "$work/engine/"
cp ../LICENSE "$work/LICENSE.txt"
cp README.md "$work/README.txt"
cd "$work"
magick "$src/../share/prokyon-personal.png" -strip -define icon:auto-resize=256,64,48,32,24,16 Prokyon.ico
llvm-windres -F pe-x86-64 -i app.rc -o app/resources.syso
llvm-windres -F pe-x86-64 -i common.rc -o setup/resources.syso

export GOOS=windows GOARCH=amd64 GOAMD64=v1
build=(go build -mod=readonly -buildvcs=false -trimpath)
flags='-s -w -H=windowsgui'
"${build[@]}" -ldflags "$flags" -o Prokyon.exe ./app

# Include the adapted format's attribution as well as compiled modules.
cp "$src/engine/THIRD_PARTY.txt" ThirdPartyNotices.txt
wixl -a x64 -o setup/Prokyon.msi Prokyon.wxs
digest=$(sha256sum setup/Prokyon.msi | cut -d' ' -f1)
name=Prokyon-Windows-x64-Setup.exe
"${build[@]}" -ldflags "$flags -X main.payloadSHA256=$digest" -o "$name" ./setup
go vet -mod=readonly ./...
python3 "$src/packaging/verify.py" "$name"
sha256sum "$name" > "$name.sha256"
mv -f -- "$name" "$name.sha256" "$out/"
printf 'Windows x64 preview (unsigned)\n%s/%s\n' "$out" "$name"
cat "$out/$name.sha256"
