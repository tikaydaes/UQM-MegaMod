#!/bin/sh
DATA_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/uqm-megamod"
CONTENT_DIR="$DATA_DIR/content"

mkdir -p "$CONTENT_DIR/packages" "$CONTENT_DIR/addons"
cp -n /app/share/uqm-megamod/content/version "$CONTENT_DIR/version" 2>/dev/null || true
if [ -f /app/share/uqm-megamod/content/packages/mm-0.8.6-content.uqm ] \
		&& [ ! -e "$CONTENT_DIR/packages/mm-0.8.6-content.uqm" ]; then
  ln -sf /app/share/uqm-megamod/content/packages/mm-0.8.6-content.uqm \
    "$CONTENT_DIR/packages/mm-0.8.6-content.uqm"
fi

exec /app/lib/uqm/UrQuanMasters \
  --contentdir="$CONTENT_DIR" \
  --configdir="$DATA_DIR" \
  "$@"
