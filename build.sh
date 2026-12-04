#!/bin/bash
# build.sh - compile the tray remote control exe (static, minimized)
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
SRC="$ROOT/src"
OUT="$ROOT/RemoteControl.exe"
GCC="$GCC_PATH"

if [ -z "$GCC" ]; then echo "ERROR: GCC_PATH not set"; exit 1; fi

# windres compile the icon resource
WINDRES="$(dirname "$GCC")/windres.exe"
if [ -x "$WINDRES" ]; then
  "$WINDRES" -O coff -i "$SRC/app_icon.rc" -o "$ROOT/app_icon.res" 2>&1 || echo "warn: windres failed, continuing without icon"
fi

OBJS=""
for f in sha1 wsock input power clipboard filexfer config server app_res tray main; do
  "$GCC" -O2 -Os -s -DUNICODE -D_UNICODE -Wall -Wextra \
    -c "$SRC/$f.c" -o "$ROOT/$f.o" 2>&1
  OBJS="$OBJS $ROOT/$f.o"
done

RES=""
[ -f "$ROOT/app_icon.res" ] && RES="$ROOT/app_icon.res"

"$GCC" -O2 -Os -s -mwindows \
  $OBJS $RES \
  -o "$OUT" \
  -lws2_32 -liphlpapi -lshell32 -luser32 -lkernel32 -lcomdlg32 -lgdi32 -ladvapi32 -lstaticcrt 2>&1 || \
"$GCC" -O2 -Os -s -mwindows \
  $OBJS $RES \
  -o "$OUT" \
  -lws2_32 -liphlpapi -lshell32 -luser32 -lkernel32 -lcomdlg32 -lgdi32 -ladvapi32

# Report size
size=$(stat -c%s "$OUT" 2>/dev/null || wc -c < "$OUT")
echo "BUILT: $OUT ($size bytes)"