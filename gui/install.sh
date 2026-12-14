#!/bin/bash
# OpenSpeedy Linux — install script
set -e

APP_NAME="OpenSpeedy Linux"
APP_ID="io.github.sunrisevalley.OpenSpeedyLinux"
DESKTOP_ID="${APP_ID}.desktop"

INSTALL_DIR="${INSTALL_DIR:-/usr/local}"
BIN_DIR="$INSTALL_DIR/bin"
LIB_DIR="$INSTALL_DIR/lib"
SHARE_DIR="$INSTALL_DIR/share/openspeedy-linux"
DESKTOP_DIR="$INSTALL_DIR/share/applications"
ICON_DIR="$INSTALL_DIR/share/icons/hicolor/scalable/apps"
ICON_PNG_DIR="$INSTALL_DIR/share/icons/hicolor/256x256/apps"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SRC_DIR="$(dirname "$SCRIPT_DIR")"

if [ -z "${VERSION:-}" ]; then
    if [ -f "$SRC_DIR/VERSION" ]; then
        VERSION="$(tr -d '[:space:]' < "$SRC_DIR/VERSION")"
    else
        VERSION="0.6.1"
    fi
fi

echo "$APP_NAME v$VERSION Installer"
echo "========================="

echo "安装到: $INSTALL_DIR"
echo "应用 ID: $APP_ID"
echo ""

# Create directories (works for both sudo and INSTALL_DIR=$HOME/.local)
if ! mkdir -p "$BIN_DIR" "$LIB_DIR" "$SHARE_DIR" "$DESKTOP_DIR" "$ICON_DIR" "$ICON_PNG_DIR" 2>/dev/null; then
    echo "错误: 无法创建目录 $BIN_DIR / $LIB_DIR / $DESKTOP_DIR"
    echo "用法: sudo ./install.sh"
    echo "或:   INSTALL_DIR=\$HOME/.local ./install.sh  (用户安装)"
    exit 1
fi

# Install binaries
if [ -f "$SRC_DIR/build/speedctl" ]; then
    cp "$SRC_DIR/build/speedctl" "$BIN_DIR/speedctl"
    chmod 755 "$BIN_DIR/speedctl"
    echo "✓ speedctl → $BIN_DIR/speedctl"
else
    echo "✗ speedctl not found (run 'make' first)"
    exit 1
fi

if [ -f "$SRC_DIR/build/libopenspeedy.so" ]; then
    cp "$SRC_DIR/build/libopenspeedy.so" "$LIB_DIR/libopenspeedy.so"
    chmod 644 "$LIB_DIR/libopenspeedy.so"
    echo "✓ libopenspeedy.so → $LIB_DIR/libopenspeedy.so"
else
    echo "✗ libopenspeedy.so not found (run 'make' first)"
    exit 1
fi

# Install GUI
if [ -f "$SRC_DIR/gui/openspeedy-gui" ]; then
    cp "$SRC_DIR/gui/openspeedy-gui" "$BIN_DIR/openspeedy-gui"
    chmod 755 "$BIN_DIR/openspeedy-gui"
    echo "✓ openspeedy-gui → $BIN_DIR/openspeedy-gui"
fi

# Install launcher
if [ -f "$SRC_DIR/gui/openspeedy" ]; then
    cp "$SRC_DIR/gui/openspeedy" "$BIN_DIR/openspeedy"
    chmod 755 "$BIN_DIR/openspeedy"
    echo "✓ openspeedy → $BIN_DIR/openspeedy"
fi

# Install version metadata (read by GUI / launcher)
if [ -f "$SRC_DIR/VERSION" ]; then
    cp "$SRC_DIR/VERSION" "$SHARE_DIR/VERSION"
    echo "✓ VERSION → $SHARE_DIR/VERSION"
fi

# Install application icon
ICON_SRC="$SRC_DIR/gui/icons/${APP_ID}.svg"
if [ -f "$ICON_SRC" ]; then
    cp "$ICON_SRC" "$ICON_DIR/${APP_ID}.svg"
    echo "✓ 应用图标 → $ICON_DIR/${APP_ID}.svg"
fi
ICON_PNG_SRC="$SRC_DIR/gui/icons/${APP_ID}.png"
if [ -f "$ICON_PNG_SRC" ]; then
    cp "$ICON_PNG_SRC" "$ICON_PNG_DIR/${APP_ID}.png"
    echo "✓ 应用图标 → $ICON_PNG_DIR/${APP_ID}.png"
fi

# Install desktop entry (rewrite Exec to the actual install location)
DESKTOP_SRC="$SRC_DIR/gui/${DESKTOP_ID}"
if [ -f "$DESKTOP_SRC" ]; then
    sed "s|^Exec=.*|Exec=$BIN_DIR/openspeedy-gui|" \
        "$DESKTOP_SRC" > "$DESKTOP_DIR/${DESKTOP_ID}"
    # Remove the old desktop entry name from earlier versions, if present.
    rm -f "$DESKTOP_DIR/openspeedy.desktop"
    echo "✓ 桌面快捷方式 → $DESKTOP_DIR/${DESKTOP_ID}"
fi

echo ""
echo "安装完成！"
echo ""
echo "使用方式："
echo "  openspeedy-gui              # 图形界面"
echo "  speedctl set 2.0            # 命令行设置速度"
echo "  speedctl run ./your_game    # 启动游戏"
echo "  openspeedy 2.0 ./your_game  # 一键启动"
