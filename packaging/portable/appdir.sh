#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
stage=$(realpath -e "${1:?usage: appdir.sh STAGE NEW_APPDIR LINUXDEPLOY_DIR}")
appdir=$(realpath -m "${2:?missing AppDir}")
tools=$(realpath -e "${3:?missing tools directory}")
(cd "$tools" && sha256sum --check --strict "$repo/packaging/portable/tool-checksums.sha256")
test ! -e "$appdir"
id=quest.entropy.kairna.Utility
portable="$repo/packaging/portable"
mkdir -p "$appdir"
for executable in bin/kairna bin/kairna-manager libexec/kairna-engine; do
    install -Dm755 "$stage/usr/$executable" "$appdir/usr/$executable"
done
install -Dm755 "$portable/kairna-utility" "$appdir/usr/bin/kairna-utility"
install -Dm644 "$portable/$id.desktop" "$appdir/usr/share/applications/$id.desktop"
install -Dm644 "$portable/$id.metainfo.xml" "$appdir/usr/share/metainfo/$id.metainfo.xml"
install -Dm644 "$repo/kde/tray/resources/kairna-app.svg" "$appdir/usr/share/icons/hicolor/scalable/apps/$id.svg"
install -Dm644 "$repo/kde/mime/packages/application-x-dwarfs.xml" "$appdir/usr/share/mime/packages/$id.xml"
install -Dm644 "$repo/kde/mime/packages/application-x-erofs.xml" "$appdir/usr/share/mime/packages/$id.erofs.xml"
install -Dm644 "$repo/kde/mime/icons/application-x-dwarfs.svg" "$appdir/usr/share/icons/hicolor/scalable/mimetypes/application-x-dwarfs.svg"
install -Dm644 "$repo/kde/mime/icons/application-x-erofs.svg" "$appdir/usr/share/icons/hicolor/scalable/mimetypes/application-x-erofs.svg"
install -Dm644 "$repo/kde/mime/icons/application-vnd.squashfs.svg" "$appdir/usr/share/icons/hicolor/scalable/mimetypes/application-vnd.squashfs.svg"
for size in 16 22; do
    dest="$appdir/usr/share/icons/hicolor/${size}x${size}"
    install -Dm644 "$repo/kde/mime/icons/application-x-erofs-$size.svg" "$dest/mimetypes/application-x-erofs.svg"
    install -Dm644 "$repo/kde/mime/icons/application-vnd.squashfs-$size.svg" "$dest/mimetypes/application-vnd.squashfs.svg"
    install -Dm644 "$repo/kde/tray/resources/kairna-app-$size.svg" "$dest/apps/$id.svg"
    install -Dm644 "$repo/kde/mime/icons/application-x-dwarfs-$size.svg" "$dest/mimetypes/application-x-dwarfs.svg"
done
ln -s "$id.svg" "$appdir/usr/share/icons/hicolor/scalable/apps/kairna.svg"
cp -a "$stage/usr/share/kairna" "$appdir/usr/share/"
install -Dm644 "$repo/LICENSE" "$appdir/usr/share/licenses/kairna/LICENSE"
install -Dm644 "$repo/THIRD_PARTY_NOTICES.md" "$appdir/usr/share/licenses/kairna/THIRD_PARTY_NOTICES.md"
if [[ -d "$stage/usr/share/licenses/kairna/dwarfs" ]]; then
    cp -a "$stage/usr/share/licenses/kairna/dwarfs" "$appdir/usr/share/licenses/kairna/"
fi

cp -a "$stage/usr/share/licenses/kairna/libsquashfs" "$appdir/usr/share/licenses/kairna/"
cp -a "$stage/usr/share/licenses/kairna/erofs-utils" "$appdir/usr/share/licenses/kairna/"
export APPIMAGE_EXTRACT_AND_RUN=1 QMAKE=${QMAKE:-qmake6}
export PATH="$tools:$PATH"
qt_plugins=$("$QMAKE" -query QT_INSTALL_PLUGINS)
required_plugins=(
    platforms/libqwayland-generic.so
    wayland-shell-integration/libxdg-shell.so
    platformthemes/libqxdgdesktopportal.so
    iconengines/libqsvgicon.so
    imageformats/libqsvg.so
    imageformats/libqjpeg.so
)
plugin_dependencies=()
for plugin in "${required_plugins[@]}"; do
    test -f "$qt_plugins/$plugin" || { echo "Missing Qt plugin: $plugin" >&2; exit 1; }
    plugin_dependencies+=(--library "$qt_plugins/$plugin")
done
"$tools/linuxdeploy-x86_64.AppImage" --appdir "$appdir" \
    --desktop-file "$appdir/usr/share/applications/$id.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/scalable/apps/$id.svg" \
    --executable "$appdir/usr/bin/kairna-manager" \
    --executable "$appdir/usr/bin/kairna" \
    --executable "$appdir/usr/libexec/kairna-engine" \
    "${plugin_dependencies[@]}" --plugin qt
for plugin in "${required_plugins[@]}"; do
    mkdir -p "$appdir/usr/plugins/$(dirname -- "$plugin")"
    mv -f "$appdir/usr/lib/${plugin##*/}" "$appdir/usr/plugins/$plugin"
done
# linuxdeploy also places explicitly supplied executables under usr/bin.
rm -f "$appdir/usr/bin/kairna-engine"
install -Dm755 "$portable/AppRun" "$appdir/AppRun"
# Use the Wayland platform plugin in the standalone packages.
find "$appdir/usr" -type f -name libqxcb.so -delete
license_dir="$appdir/usr/share/licenses/kairna"
for package in "$appdir/usr/share/doc/"*; do
    dpkg-query -W -f='${binary:Package}\t${Version}\t${source:Package}\t${source:Version}\n' "${package##*/}"
done | sort -u > "$license_dir/portable-debian-sources.tsv"
