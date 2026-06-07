#!/usr/bin/env sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
GAME_DIR=${1:-$HERE/rhythmosplay_1.1.12}
BIN=${CAANOO_LAYER_BIN:-$HERE/../build/caanoo-layer}
AUTO_EXIT=${CAANOO_AUTO_EXIT_AFTER_FRAMES:-}
GLES_BACKEND=${CAANOO_GLES_BACKEND:-}
EXTRA_GLES=""
if [ -n "$GLES_BACKEND" ]; then
  EXTRA_GLES="--gles-backend $GLES_BACKEND"
fi
if [ -n "$AUTO_EXIT" ]; then
  exec "$BIN" $EXTRA_GLES --auto-exit-after-frames "$AUTO_EXIT" --game-dir "$GAME_DIR" "$GAME_DIR/rhythmosplay_1.1.12.101026-caanoo.gpe"
fi
exec "$BIN" $EXTRA_GLES --game-dir "$GAME_DIR" "$GAME_DIR/rhythmosplay_1.1.12.101026-caanoo.gpe"
