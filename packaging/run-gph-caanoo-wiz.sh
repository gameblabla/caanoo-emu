#!/bin/sh
# Launch the GPH Caanoo/WIZ AppImage forcing the Qt xcb platform plugin.
#
# linuxdeploy / the bundled Qt do not ship a working Wayland platform plugin, so
# on a Wayland session Qt must be told to use xcb (X11/XWayland).  Keep this
# script next to the .AppImage.  Any arguments (a games folder or a .gpe) are
# passed through.
set -eu

DIR="$(cd "$(dirname "$0")" && pwd)"

# Pick the AppImage sitting next to this script (first match).
APPIMAGE="${CAANOO_APPIMAGE:-}"
if [ -z "$APPIMAGE" ]; then
    for f in "$DIR"/GPH*Caanoo*WIZ*.AppImage "$DIR"/*.AppImage; do
        [ -e "$f" ] && { APPIMAGE="$f"; break; }
    done
fi

if [ -z "${APPIMAGE:-}" ] || [ ! -e "$APPIMAGE" ]; then
    echo "run-gph-caanoo-wiz: no .AppImage found next to this script." >&2
    echo "Set CAANOO_APPIMAGE=/path/to/GPH-Caanoo-WIZ.AppImage and retry." >&2
    exit 1
fi

export QT_QPA_PLATFORM=xcb
exec "$APPIMAGE" "$@"
