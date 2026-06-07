#!/usr/bin/env bash
# Build a GPH Caanoo/WIZ AppImage with linuxdeploy + the Qt plugin.
#
# Usage:
#   packaging/build-appimage.sh
#
# Requirements: a working Qt6 dev environment (qmake, the same one used to build
# build/caanoo-layer-qt) and network access the first time to fetch the
# linuxdeploy tools (override with LINUXDEPLOY / LINUXDEPLOY_QT to use local
# copies).  Produces  GPH_Caanoo_WIZ-<arch>.AppImage  in the repo root, next to a
# copy of run-gph-caanoo-wiz.sh which forces the Qt xcb platform plugin (Wayland
# is not yet supported by the bundled Qt).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

ARCH="${ARCH:-$(uname -m)}"
APPDIR="$ROOT/build/AppDir"
THIRD_LIB="$ROOT/third_party/build/lib"
DOWNLOADS="$ROOT/build/appimage-tools"

LINUXDEPLOY="${LINUXDEPLOY:-$DOWNLOADS/linuxdeploy-$ARCH.AppImage}"
LINUXDEPLOY_QT="${LINUXDEPLOY_QT:-$DOWNLOADS/linuxdeploy-plugin-qt-$ARCH.AppImage}"

# ---------------------------------------------------------------------------
# 1. Build the Qt front end (also rebuilds the in-process runtime + libs).
# ---------------------------------------------------------------------------
echo ">> Building caanoo-layer-qt"
qmake -o Makefile.qt CaanooLayerQt.pro
make -f Makefile.qt -j"$(nproc)" build/caanoo-layer-qt

if [ ! -d "$THIRD_LIB" ]; then
    echo "!! $THIRD_LIB is missing; run 'make -f Makefile.sdl2' once to build the bundled SDL/GLES libraries." >&2
    exit 1
fi

# ---------------------------------------------------------------------------
# 2. Lay out the AppDir.
# ---------------------------------------------------------------------------
echo ">> Preparing AppDir"
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" \
         "$APPDIR/usr/lib" \
         "$APPDIR/usr/bin/third_party/build/lib" \
         "$APPDIR/usr/share/applications" \
         "$APPDIR/usr/share/icons/hicolor/32x32/apps" \
         "$APPDIR/apprun-hooks"

cp -v build/caanoo-layer-qt "$APPDIR/usr/bin/"

# The bundled SDL 1.2 / EGL / GLES (gles1vk) libraries are dlopened at runtime
# *relative to the executable* (<exedir>/third_party/build/lib).  Putting them
# there lets the binary find them on its own with no LD_PRELOAD/LD_LIBRARY_PATH.
# We also copy them into usr/lib so linuxdeploy can pull in their transitive deps.
RELLIB="$APPDIR/usr/bin/third_party/build/lib"
cp -av "$THIRD_LIB"/. "$RELLIB/"
cp -av "$THIRD_LIB"/*.so* "$APPDIR/usr/lib/" 2>/dev/null || true

# sdl12-compat dlopens the real SDL2 (also via the relative search path), so
# bundle the host copy into BOTH the relative dir and usr/lib.
for cand in /usr/lib/libSDL2-2.0.so.0 /usr/lib64/libSDL2-2.0.so.0 /usr/lib/*/libSDL2-2.0.so.0; do
    if [ -e "$cand" ]; then
        cp -v "$cand" "$RELLIB/"
        cp -v "$cand" "$APPDIR/usr/lib/"
        ( cd "$RELLIB" && ln -sf libSDL2-2.0.so.0 libSDL2.so )
        break
    fi
done

# Desktop + icon (name must match Icon= in the .desktop).
cp -v packaging/gph-caanoo-wiz.desktop "$APPDIR/usr/share/applications/"
cp -v caanoo.png "$APPDIR/usr/share/icons/hicolor/32x32/apps/gph-caanoo-wiz.png"
cp -v caanoo.png "$APPDIR/gph-caanoo-wiz.png"

# Force the Qt xcb platform plugin and expose bundled libraries at runtime.
# linuxdeploy's generated AppRun sources every apprun-hooks/*.sh.
cat > "$APPDIR/apprun-hooks/force-xcb.sh" <<'HOOK'
export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-xcb}"
export LD_LIBRARY_PATH="$APPDIR/usr/lib:$APPDIR/usr/bin/third_party/build/lib:${LD_LIBRARY_PATH:-}"
export CAANOO_SDL12_LIBRARY="${CAANOO_SDL12_LIBRARY:-$APPDIR/usr/bin/third_party/build/lib/libSDL-1.2.so.0}"
HOOK

# ---------------------------------------------------------------------------
# 3. Fetch linuxdeploy tools if needed.
# ---------------------------------------------------------------------------
mkdir -p "$DOWNLOADS"
fetch() { # url dest
    [ -x "$2" ] && return 0
    echo ">> Downloading $(basename "$2")"
    curl -L --fail -o "$2" "$1"
    chmod +x "$2"
}
fetch "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-$ARCH.AppImage" "$LINUXDEPLOY"
fetch "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-$ARCH.AppImage" "$LINUXDEPLOY_QT"

# ---------------------------------------------------------------------------
# 4. Bundle dependencies and package.
# ---------------------------------------------------------------------------
echo ">> Running linuxdeploy"
export PATH="$DOWNLOADS:$PATH"          # so linuxdeploy finds the qt plugin
export QMAKE="${QMAKE:-$(command -v qmake)}"
export OUTPUT="GPH_Caanoo_WIZ-$ARCH.AppImage"

EXTRA_LIBS=()
for so in "$APPDIR"/usr/bin/third_party/build/lib/lib*.so.*; do
    EXTRA_LIBS+=( -l "$so" )
done

"$LINUXDEPLOY" --appdir "$APPDIR" \
    -e "$APPDIR/usr/bin/caanoo-layer-qt" \
    -d "$APPDIR/usr/share/applications/gph-caanoo-wiz.desktop" \
    -i "$APPDIR/gph-caanoo-wiz.png" \
    "${EXTRA_LIBS[@]}" \
    --plugin qt \
    --output appimage

cp -v packaging/run-gph-caanoo-wiz.sh "$ROOT/"
chmod +x "$ROOT/run-gph-caanoo-wiz.sh"

echo ">> Done: $ROOT/$OUTPUT"
echo ">> On Wayland, launch via:  ./run-gph-caanoo-wiz.sh   (forces QT_QPA_PLATFORM=xcb)"
