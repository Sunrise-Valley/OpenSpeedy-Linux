#!/bin/bash
# Build a portable single-file AppImage for OpenSpeedy Linux.
#
# Usage: packaging/build-appimage.sh
# Env overrides:
#   APPIMAGETOOL=/path/to/appimagetool   use an existing appimagetool AppImage
#   OUT_DIR=/path/to/out                 output directory (default: build/)
#
# The AppImage uses the host Python 3 + GTK 3 (python3-gi) installation;
# libopenspeedy.so, speedctl, the launcher and GUI script are bundled.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APP_ID="io.github.sunrisevalley.OpenSpeedyLinux"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
ARCH="${ARCH:-x86_64}"
OUT_DIR="${OUT_DIR:-$ROOT/build}"
TOOLS_DIR="$ROOT/build/tools"
APPDIR="$ROOT/build/AppDir"
OUTPUT="$OUT_DIR/OpenSpeedy-Linux-${VERSION}-${ARCH}.AppImage"
APPIMAGETOOL="${APPIMAGETOOL:-$TOOLS_DIR/appimagetool-${ARCH}.AppImage}"

echo "==> Building OpenSpeedy Linux v$VERSION ($ARCH) AppImage"
make -C "$ROOT" all >/dev/null

if [ ! -x "$APPIMAGETOOL" ]; then
    mkdir -p "$TOOLS_DIR"
    echo "==> Downloading appimagetool..."
    curl -fsSL --retry 3 --max-time 120 \
        -o "$APPIMAGETOOL" \
        "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-${ARCH}.AppImage"
    chmod +x "$APPIMAGETOOL"
fi

rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" \
         "$APPDIR/usr/lib" \
         "$APPDIR/usr/share/applications" \
         "$APPDIR/usr/share/icons/hicolor/256x256/apps" \
         "$APPDIR/usr/share/icons/hicolor/scalable/apps" \
         "$APPDIR/usr/share/openspeedy-linux"

# Binaries and scripts
cp "$ROOT/build/speedctl" "$ROOT/gui/openspeedy-gui" "$ROOT/gui/openspeedy" \
   "$APPDIR/usr/bin/"
chmod 755 "$APPDIR/usr/bin/speedctl" \
          "$APPDIR/usr/bin/openspeedy-gui" \
          "$APPDIR/usr/bin/openspeedy"
cp "$ROOT/build/libopenspeedy.so" "$APPDIR/usr/lib/libopenspeedy.so"
chmod 755 "$APPDIR/usr/lib/libopenspeedy.so"

# Version metadata
cp "$ROOT/VERSION" "$APPDIR/usr/share/openspeedy-linux/VERSION"

# Icons
ICON_PNG="$ROOT/gui/icons/${APP_ID}.png"
ICON_SVG="$ROOT/gui/icons/${APP_ID}.svg"
cp "$ICON_PNG" "$APPDIR/${APP_ID}.png"
cp "$ICON_PNG" "$APPDIR/.DirIcon"
cp "$ICON_PNG" "$APPDIR/usr/share/icons/hicolor/256x256/apps/${APP_ID}.png"
cp "$ICON_SVG" "$APPDIR/usr/share/icons/hicolor/scalable/apps/${APP_ID}.svg"

# Desktop entry: in the AppImage the launcher is resolved via PATH/AppRun
sed "s|^Exec=.*|Exec=openspeedy-gui|" \
    "$ROOT/gui/${APP_ID}.desktop" > "$APPDIR/${APP_ID}.desktop"
cp "$APPDIR/${APP_ID}.desktop" "$APPDIR/usr/share/applications/${APP_ID}.desktop"

cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/bash
HERE="${APPDIR:-$(cd "$(dirname "$0")" && pwd)}"
export OPENSPEEDY_LIB="$HERE/usr/lib/libopenspeedy.so"
export OPENSPEEDY_SPEEDCTL="$HERE/usr/bin/speedctl"
export PATH="$HERE/usr/bin:$PATH"

show_error() {
    echo "$1" >&2
    if command -v zenity >/dev/null 2>&1; then
        zenity --error --text="$1" >/dev/null 2>&1 || true
    elif command -v kdialog >/dev/null 2>&1; then
        kdialog --error "$1" >/dev/null 2>&1 || true
    fi
}

if ! command -v python3 >/dev/null 2>&1; then
    show_error "OpenSpeedy Linux requires python3 on the host system."
    exit 1
fi
if ! python3 -c 'import gi; gi.require_version("Gtk", "3.0"); from gi.repository import Gtk, GdkPixbuf' >/dev/null 2>&1; then
    show_error "OpenSpeedy Linux requires python3-gi / GTK 3 and GdkPixbuf (librsvg2-common recommended)."
    exit 1
fi
exec python3 "$HERE/usr/bin/openspeedy-gui" "$@"
EOF
chmod 755 "$APPDIR/AppRun"

mkdir -p "$OUT_DIR"
rm -f "$OUTPUT"
echo "==> Packaging AppImage..."
APPIMAGE_EXTRACT_AND_RUN=1 ARCH="$ARCH" \
    "$APPIMAGETOOL" "$APPDIR" "$OUTPUT"

echo "==> Portable executable: $OUTPUT"
ls -lh "$OUTPUT"
