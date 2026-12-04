#!/bin/bash
# build_mingw.sh - compile with MinGW-w64 (real GCC), static CRT, minimized
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
SRC="$ROOT/src"
OUT="${OUTPUT_EXE:-$ROOT/RemoteControl.exe}"
GCC="${GCC_PATH:?GCC_PATH not set}"

# windres the icon resource
WINDRES="$(dirname "$GCC")/windres.exe"
if [ ! -x "$WINDRES" ]; then echo "ERROR: windres missing; refusing to build without application icon"; exit 1; fi
if [ ! -f "$SRC/app.ico" ]; then echo "ERROR: app.ico missing"; exit 1; fi
"$WINDRES" -O coff -i "$SRC/app_icon.rc" -o "$ROOT/app_icon.res" 2>&1

OBJS=""
# qrcodegen lives in lib/, not src/
"$GCC" -O2 -Os -Wall -Wextra \
  -c "$ROOT/lib/qrcodegen.c" -o "$ROOT/qrcodegen.o" 2>&1
OBJS="$OBJS $ROOT/qrcodegen.o"
for f in sha1 wsock input power clipboard filexfer config server app_res tray main; do
  "$GCC" -O2 -Os -DUNICODE -D_UNICODE -Wall -Wextra -I "$ROOT/lib" \
    -c "$SRC/$f.c" -o "$ROOT/$f.o" 2>&1
  OBJS="$OBJS $ROOT/$f.o"
done

"$GCC" -O2 -Os -mwindows -static -static-libgcc \
  $OBJS "$ROOT/app_icon.res" \
  -o "$OUT" \
  -lws2_32 -liphlpapi -lshell32 -luser32 -lkernel32 -lcomdlg32 -lgdi32 -ladvapi32 -lpowrprof -lbcrypt 2>&1

"$GCC" -s "$OUT" -o "$OUT.strip" 2>/dev/null && mv "$OUT.strip" "$OUT" || true

size=$(stat -c%s "$OUT" 2>/dev/null || wc -c < "$OUT")
echo "BUILT: $OUT ($size bytes)"
