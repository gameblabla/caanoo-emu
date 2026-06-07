#!/bin/sh
set -eu

if [ "$#" -lt 2 ]; then
    echo "usage: $0 /path/to/VK-GL-CTS /install/prefix [deqp-egl-build-dir]" >&2
    exit 2
fi

CTS_ROOT=$1
PREFIX=$2
BUILD_DIR=${3:-"$CTS_ROOT/../cts_build_gles1vk"}
LOG_DIR=${G1VK_CTS_LOG_DIR:-"$PWD/cts-logs"}
mkdir -p "$BUILD_DIR" "$LOG_DIR"

export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export CMAKE_PREFIX_PATH="$PREFIX${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
export CMAKE_LIBRARY_PATH="$PREFIX/lib${CMAKE_LIBRARY_PATH:+:$CMAKE_LIBRARY_PATH}"
export CMAKE_INCLUDE_PATH="$PREFIX/include${CMAKE_INCLUDE_PATH:+:$CMAKE_INCLUDE_PATH}"

cmake -S "$CTS_ROOT" -B "$BUILD_DIR" -G Ninja \
    -DDEQP_TARGET=x11_egl \
    -DCMAKE_BUILD_TYPE=Release \
    -DGLES_ALLOW_DIRECT_LINK=ON \
    -DDEQP_DISABLE_VK_VIDEO_TESTS=ON \
    -DEGL_LIBRARY="$PREFIX/lib/libEGL.so" \
    -DEGL_INCLUDE_PATH="$PREFIX/include" \
    > "$LOG_DIR/cts_configure.log" 2>&1

cmake --build "$BUILD_DIR" --target deqp-egl --parallel "${G1VK_CTS_JOBS:-2}" \
    > "$LOG_DIR/cts_build_deqp_egl.log" 2>&1

export LD_LIBRARY_PATH="$PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
RUNNER=""
if [ -z "${DISPLAY:-}" ] && command -v xvfb-run >/dev/null 2>&1; then
    RUNNER="xvfb-run -a"
fi

$RUNNER "$BUILD_DIR/modules/egl/deqp-egl" \
    --deqp-case='dEQP-EGL.info.*,dEQP-EGL.functional.get_proc_address.*,dEQP-EGL.functional.color_clears.single_context.gles1.*_pbuffer,dEQP-EGL.functional.create_context.*gles1*,dEQP-EGL.functional.create_surface.pbuffer.*' \
    --deqp-surface-type=pbuffer \
    --deqp-visibility=hidden \
    --deqp-log-filename="$LOG_DIR/deqp_egl_gles1_smoke.qpa" \
    > "$LOG_DIR/deqp_egl_gles1_smoke.stdout" 2>&1
