#!/bin/bash
set -euo pipefail

die() { echo "WeakKey: $*" >&2; exit 1; }
qt_root=${QT_ROOT_DIR:-}
capture=false
skip_dmg=false
while (($#)); do
    case "$1" in
        --qt-root) [[ -n ${2:-} ]] || die "Missing --qt-root path"; qt_root=$2; shift 2 ;;
        --capture-shots) capture=true; shift ;;
        --skip-dmg) skip_dmg=true; shift ;;
        *) die "Usage: $0 [--qt-root PATH] [--capture-shots] [--skip-dmg]" ;;
    esac
done
[[ $(uname -s) == Darwin && $(uname -m) == arm64 ]] || die "Requires an arm64 macOS host"
if [[ -z $qt_root ]]; then
    deploy=$(command -v macdeployqt || command -v macdeployqt6 || true)
    if [[ -n $deploy ]]; then
        qt_root=$(dirname "$(dirname "$deploy")")
    else
        qt_root=/opt/homebrew/opt/qtbase
    fi
fi
export QT_ROOT_DIR
QT_ROOT_DIR=$(cd "$qt_root" && pwd -P)
deploy="$QT_ROOT_DIR/bin/macdeployqt"
[[ -x $deploy && -f $QT_ROOT_DIR/lib/cmake/Qt6/Qt6Config.cmake ]] || die "Specify a Qt 6 desktop prefix with --qt-root"

cd "$(dirname "$0")/.."
root=$PWD
preset=macos-arm64-release
version=$(cat VERSION)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "Invalid VERSION"
out=$root/build/artifacts
mkdir -p "$out"
(
work=$(mktemp -d "${TMPDIR:-/tmp}/weakkey.XXXXXXXX")
stage=$work/stage
mount=$work/volume
mounted=false
cleanup() {
    if $mounted; then
        hdiutil detach "$mount" || hdiutil detach "$mount" -force || return 1
    fi
    rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

# Invalidate cached Qt component paths when switching SDKs in the same build tree.
export PATH="$QT_ROOT_DIR/bin:$PATH"
cmake --preset "$preset" -U 'Qt6*_DIR' -DQt6_DIR="$QT_ROOT_DIR/lib/cmake/Qt6" \
    -DCMAKE_PREFIX_PATH="$QT_ROOT_DIR" -DCMAKE_INSTALL_RPATH="$QT_ROOT_DIR/lib"
cmake --build --preset "$preset" --parallel
ctest --preset "$preset" --output-on-failure --no-tests=error --output-log "$out/ctest.log"
cmake --install "build/$preset" --prefix "$stage"
app=$stage/WeakKey.app
contents=$app/Contents
exe=$contents/MacOS/WeakKey
[[ -x $exe ]] || die "CMake must install WeakKey.app (BUNDLE DESTINATION .)"
[[ $(lipo -archs "$exe") == arm64 ]] || die "Expected a thin arm64 executable"
[[ $(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$contents/Info.plist") == "$version" ]] || die "Bundle version mismatch"
minos=$(otool -l "$exe" | awk '$1 == "minos" {print $2}')
[[ $minos == 13.3 || $minos == 13.3.0 ]] || die "Expected WeakKey minos 13.3, got ${minos:-missing}"
"$deploy" "$app" -always-overwrite -verbose=2
[[ -f $contents/PlugIns/platforms/libqcocoa.dylib ]] || die "Missing Cocoa platform plugin"
# The Widgets app only needs local platform, style and image support.
rm -rf "$contents/PlugIns/"{tls,networkinformation,generic} "$contents/Frameworks/QtNetwork.framework"
mkdir -p "$contents/Resources/legal"
if [[ ! -s $contents/Resources/qt.conf ]]; then
    # Qt kits resolve the prefix from Contents or from Contents/MacOS.
    printf '[Paths]\nPlugins=PlugIns, ../PlugIns\n' > "$contents/Resources/qt.conf"
fi
cp -R LICENSE THIRD_PARTY_NOTICES.md licenses "$contents/Resources/legal/"
[[ -s $contents/Resources/legal/licenses/Qt-Third-Party.txt ]] || die "Missing Qt third-party notices"

audit_path() {
    case "$1" in
        *QtNetwork*|*/opt/homebrew/*|*/usr/local/*|*"$QT_ROOT_DIR"*) die "Unsafe Qt dependency in $binary: $1" ;;
        @rpath/*) [[ -e "$contents/Frameworks/${1#@rpath/}" ]] || die "Unresolved dependency in $binary: $1" ;;
        @loader_path|@loader_path/*|@executable_path|@executable_path/*|/System/Library/*|/usr/lib/*) ;;
        *) die "External dependency or search path in $binary: $1" ;;
    esac
}
# Check all slices, including framework executables with no file extension.
search_paths() {
    otool -arch all -l "$1" | awk '/cmd LC_RPATH$/ {r=1;next}
        r && / path / {sub(/^[[:space:]]*path /,"");sub(/ \(offset .*/,"");print;r=0}' | sort -u
}
find "$contents" -type f -print0 > "$work/files"
while IFS= read -r -d '' binary; do
    kind=$(file -b "$binary")
    [[ $kind == *Mach-O* ]] || continue
    lipo "$binary" -verify_arch arm64
    # A newer framework would raise the minimum OS despite the app's deployment target.
    otool -arch arm64 -l "$binary" | awk '
        $1 == "minos" {
            split($2, v, ".")
            if (v[1] > 13 || (v[1] == 13 && (v[2] > 3 || (v[2] == 3 && v[3] > 0)))) exit 1
        }' || die "Dependency requires newer than macOS 13.3: $binary"
    echo "Auditing $binary"
    # Homebrew can leave absolute install IDs and transitive dylib references.
    # Only rewrite a path when its counterpart has already been deployed.
    otool -arch all -L "$binary" | sed -nE 's/^[[:space:]]+(.+) \(compatibility version .*$/\1/p' | sort -u > "$work/original"
    while IFS= read -r dep; do
        case "$dep" in
            @rpath/libz.1.dylib)
                # Homebrew FreeType can reference zlib through a build-only rpath.
                if [[ ! -f $contents/Frameworks/libz.1.dylib ]]; then
                    install_name_tool -change "$dep" /usr/lib/libz.1.dylib "$binary"
                fi ;;
            /opt/homebrew/*|/usr/local/*|"$QT_ROOT_DIR"/*)
                case "$dep" in
                    *.framework/*) local_name=${dep##*/lib/} ;;
                    *.dylib) local_name=${dep##*/} ;;
                    *) die "Unexpected library: $dep" ;;
                esac
                target="$contents/Frameworks/$local_name"
                [[ -f $target ]] || die "Missing local copy of $dep"
                if [[ $target -ef $binary ]]; then
                    install_name_tool -id "@rpath/$local_name" "$binary"
                else
                    install_name_tool -change "$dep" "@executable_path/../Frameworks/$local_name" "$binary"
                fi ;;
        esac
    done < "$work/original"
    search_paths "$binary" > "$work/rpaths"
    while IFS= read -r rpath; do
        case "$rpath" in
            /opt/homebrew/*|/usr/local/*|"$QT_ROOT_DIR"/*)
                install_name_tool -delete_rpath "$rpath" "$binary" ;;
        esac
    done < "$work/rpaths"
    otool -arch all -L "$binary" | tee "$work/links"
    sed -nE '/^[[:space:]]/ { s/^[[:space:]]+//; s/ \(compatibility version .*$//; p; }' "$work/links" > "$work/deps"
    search_paths "$binary" >> "$work/deps"
    while IFS= read -r dep; do audit_path "$dep"; done < "$work/deps"
    if [[ $binary != "$exe" ]]; then
        codesign --force --sign - --timestamp=none "$binary"
    fi
done < "$work/files"
find "$contents" -depth -type d \( -name '*.framework' -o -name '*.app' -o -name '*.xpc' \) -print0 > "$work/bundles"
while IFS= read -r -d '' bundle; do
    codesign --force --sign - --timestamp=none "$bundle"
done < "$work/bundles"
codesign --force --sign - --timestamp=none "$app"
codesign --verify --deep --strict --verbose=2 "$app"

dmg="WeakKey-$version-macos-arm64.dmg"
if ! $skip_dmg; then
    dmg_root=$work/dmg
    mkdir "$dmg_root" "$mount"
    mv "$app" "$dmg_root/"
    ln -s /Applications "$dmg_root/Applications"
    hdiutil create -volname "WeakKey" -srcfolder "$dmg_root" -format UDZO -ov "$work/$dmg"
    hdiutil verify "$work/$dmg"
    hdiutil attach -readonly -nobrowse -mountpoint "$mount" "$work/$dmg"
    mounted=true
    [[ $(readlink "$mount/Applications") == /Applications ]] || die "Missing Applications link"
    app=$mount/WeakKey.app
fi
isolated="$work/中文 路径验收"
mkdir -p "$isolated/home" "$isolated/tmp"
ditto "$app" "$isolated/WeakKey.app"
codesign --verify --deep --strict --verbose=2 "$isolated/WeakKey.app"
run_isolated() (
    cd "$isolated"
    env -i PATH=/usr/bin:/bin:/usr/sbin:/sbin HOME="$isolated/home" TMPDIR="$isolated/tmp/" \
        LANG=en_US.UTF-8 ./WeakKey.app/Contents/MacOS/WeakKey "$@"
)
for lang in en zh-CN; do
    short=${lang%%-*}
    db="$isolated/练习 $short.sqlite3"
    run_isolated --lang "$lang" --smoke-test --db "$db"
    [[ -s $db ]] || die "Missing isolated database for $lang"
    if $capture; then
        shots="$isolated/$short"
        run_isolated --lang "$lang" --db "$db" --import "$root/tests/fixtures/synthetic_regression.json" --capture-shots "$shots"
        images=("$shots"/*.png)
        [[ ${#images[@]} -ge 10 ]] || die "Expected at least 10 screenshots for $lang, found ${#images[@]}"
        for image in "${images[@]}"; do
            [[ -s $image && $(od -An -N8 -tx1 "$image" | tr -d ' \n') == 89504e470d0a1a0a ]] || die "Invalid PNG: $image"
        done
        mkdir -p "$out/screenshots"
        rm -rf "$out/screenshots/$short"
        mv "$shots" "$out/screenshots/$short"
    fi
done
if ! $skip_dmg; then
    (cd "$work" && shasum -a 256 "$dmg" > "$dmg.sha256")
    mv "$work/$dmg" "$work/$dmg.sha256" "$out/"
    cat "$out/$dmg.sha256"
fi
) 2>&1 | tee "$out/macos-build.log"
