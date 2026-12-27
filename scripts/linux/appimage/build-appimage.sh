#!/usr/bin/env bash
set -euo pipefail

# Package a prebuilt OIViewer Linux build as an AppImage.
#
# Usage:
#   ./scripts/linux/appimage/build-appimage.sh <runtime_archive.7z> <output_dir>
#
# The runtime archive name provides the package version, Linux architecture,
# and libc variant used to name and build the AppImage.
#
# glibc AppImages are assembled with linuxdeploy, which also rewrites RPATH.
# musl AppImages use appimagetool directly (linuxdeploy is a glibc binary and
# cannot run on a musl runtime), so the AppRun script sets LD_LIBRARY_PATH.
#
# Output: <output_dir>/OIV-<version>-<platform>-<architecture>-<glibc|musl>[-<toolchain>].AppImage

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
APP_ID="org.openimageviewer.OIViewer"
ICON_SRC="${REPO_DIR}/OIViewer/AppIcons/OIVIconRelease.png"

INPUT="${1:?Usage: $0 <runtime_archive.7z> <output_dir>}"
OUTPUT_DIR="${2:?Usage: $0 <runtime_archive.7z> <output_dir>}"
archive_name="$(basename "$INPUT")"
if [[ "$archive_name" =~ ^OIV-(.+)-([^-]+)-([^-]+)-(glibc|musl)(-([^-]+))?\.7z$ ]]; then
    PACKAGE_VERSION="${BASH_REMATCH[1]}"
    PLATFORM="${BASH_REMATCH[2]}"
    ARCHITECTURE="${BASH_REMATCH[3]}"
    LIBRARY="${BASH_REMATCH[4]}"
    TOOLCHAIN="${BASH_REMATCH[6]:-}"
else
    echo "Error: runtime archive name must include its version, platform, architecture, and libc variant: $archive_name" >&2
    exit 1
fi
if [[ "$PLATFORM" != "linux" ]]; then
    echo "Error: AppImage input must target Linux, got '$PLATFORM'" >&2
    exit 1
fi

case "$ARCHITECTURE" in
    x64) APPIMAGE_ARCH="x86_64" ;;
    *) echo "Error: unsupported AppImage architecture '$ARCHITECTURE'" >&2; exit 1 ;;
esac

APPIMAGE_BASE="OIV-${PACKAGE_VERSION}-${PLATFORM}-${ARCHITECTURE}-${LIBRARY}"
if [[ -n "$TOOLCHAIN" ]]; then
    APPIMAGE_BASE="$APPIMAGE_BASE-$TOOLCHAIN"
fi
OUTPUT_APPIMAGE="${OUTPUT_DIR%/}/${APPIMAGE_BASE}.AppImage"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
APPDIR="${WORK}/AppDir"

command -v 7z >/dev/null 2>&1 || { echo "Error: 7z is required to extract runtime archives" >&2; exit 1; }
extracted="${WORK}/runtime"
mkdir -p "$extracted"
7z x -y "$INPUT" "-o${extracted}" >/dev/null
binary="$(find "$extracted" -type f -name OIViewer -print -quit)"
test -n "$binary" || { echo "Error: OIViewer executable not found in $INPUT" >&2; exit 1; }
BIN_DIR="$(dirname "$binary")"

test -x "${BIN_DIR}/OIViewer" || { echo "Error: OIViewer executable not found in $BIN_DIR" >&2; exit 1; }
test -d "${BIN_DIR}/Resources" || { echo "Error: Resources directory not found in $BIN_DIR" >&2; exit 1; }
test -f "$ICON_SRC" || { echo "Error: icon not found at $ICON_SRC" >&2; exit 1; }

APP_VERSION="$("${BIN_DIR}/OIViewer" --version 2>/dev/null | head -n1 | awk '{print $NF}')" 2>/dev/null || true
APP_VERSION="${APP_VERSION:-${PACKAGE_VERSION}}"

echo "=== Assembling AppDir (OIViewer ${APP_VERSION}, ${PLATFORM}, ${ARCHITECTURE}, ${LIBRARY}) ==="
mkdir -p "${APPDIR}/usr/bin"
mkdir -p "${APPDIR}/usr/share/applications"
mkdir -p "${APPDIR}/usr/share/icons/hicolor/256x256/apps"
mkdir -p "${APPDIR}/usr/share/metainfo"

# Binary and shared libraries, flat in usr/bin with a runtime-library AppRun.
cp "${BIN_DIR}/OIViewer" "${APPDIR}/usr/bin/OIViewer"
shopt -s nullglob
libs=("${BIN_DIR}"/*.so*)
shopt -u nullglob
if [ ${#libs[@]} -gt 0 ]; then
    cp "${libs[@]}" "${APPDIR}/usr/bin/"
fi
# Resources is required above; ShaderCache is only present in Vulkan builds.
cp -R "${BIN_DIR}/Resources" "${APPDIR}/usr/bin/Resources"
if [ -d "${BIN_DIR}/ShaderCache" ]; then
    cp -R "${BIN_DIR}/ShaderCache" "${APPDIR}/usr/bin/ShaderCache"
fi
chmod +x "${APPDIR}/usr/bin/OIViewer"

# Desktop entry, icon, and metainfo.
cp "${SCRIPT_DIR}/oiviewer.desktop" "${APPDIR}/usr/share/applications/${APP_ID}.desktop"
cp "$ICON_SRC" "${APPDIR}/usr/share/icons/hicolor/256x256/apps/${APP_ID}.png"
cp "${SCRIPT_DIR}/oiviewer.metainfo.xml" "${APPDIR}/usr/share/metainfo/${APP_ID}.metainfo.xml"

# AppRun launches the binary and points the loader at the bundled libraries.
cat > "${APPDIR}/AppRun" <<'APPEOF'
#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
export LD_LIBRARY_PATH="${HERE}/usr/bin:${LD_LIBRARY_PATH:-}"
exec "${HERE}/usr/bin/OIViewer" "$@"
APPEOF
chmod +x "${APPDIR}/AppRun"

# appimagetool expects the desktop entry and icon at the AppDir root.
cp "${SCRIPT_DIR}/oiviewer.desktop" "${APPDIR}/${APP_ID}.desktop"
cp "$ICON_SRC" "${APPDIR}/${APP_ID}.png"

mkdir -p "$(dirname "$OUTPUT_APPIMAGE")"
echo "Output: ${OUTPUT_APPIMAGE}"

if [ "$LIBRARY" = "musl" ]; then
    echo "=== Building musl AppImage with appimagetool ==="
    wget -q -O "${WORK}/appimagetool" \
        "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-${APPIMAGE_ARCH}.AppImage"
    chmod +x "${WORK}/appimagetool"
    ARCH="$APPIMAGE_ARCH" "${WORK}/appimagetool" "${APPDIR}" "${OUTPUT_APPIMAGE}"
else
    echo "=== Building glibc AppImage with linuxdeploy ==="
    LINUXDEPLOY="${LINUXDEPLOY:-}"
    if [ -z "$LINUXDEPLOY" ]; then
        LINUXDEPLOY="${WORK}/linuxdeploy-${APPIMAGE_ARCH}.AppImage"
        wget -q -O "$LINUXDEPLOY" \
            "https://github.com/linuxdeploy/linuxdeploy/releases/latest/download/linuxdeploy-${APPIMAGE_ARCH}.AppImage"
        chmod +x "$LINUXDEPLOY"
    fi
    outdir="${WORK}/out"
    mkdir -p "$outdir"
    ( cd "$outdir" && "${LINUXDEPLOY}" \
        --appdir "${APPDIR}" \
        --desktop-file "${APPDIR}/usr/share/applications/${APP_ID}.desktop" \
        --icon-file "${APPDIR}/usr/share/icons/hicolor/256x256/apps/${APP_ID}.png" \
        --output appimage )
    built="$(find "$outdir" -maxdepth 1 -name '*.AppImage' -type f | head -n1)"
    test -n "$built" || { echo "Error: linuxdeploy did not produce an AppImage" >&2; exit 1; }
        mv "$built" "${OUTPUT_APPIMAGE}"
fi

echo ""
echo "=== Done: ${OUTPUT_APPIMAGE} ==="
