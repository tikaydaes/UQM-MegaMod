#!/bin/sh
DATA_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/uqm-megamod"
CONTENT_DIR="$DATA_DIR/content"

if [ ! -d "$CONTENT_DIR/packages" ]; then
  mkdir -p "$CONTENT_DIR/packages" "$CONTENT_DIR/addons"
  cp -n /app/share/uqm-megamod/content/version "$CONTENT_DIR/version" 2>/dev/null || true
fi

exec /app/lib/uqm/UrQuanMasters \
  --contentdir="$CONTENT_DIR" \
  --configdir="$DATA_DIR" \
  "$@"
