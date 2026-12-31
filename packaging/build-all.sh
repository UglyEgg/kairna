#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
cd "$repo"
build=${1:?usage: build-all.sh BUILD_DIR STAGING_DIR}
stage=${2:?staging directory required}
# Claim a new directory without deleting or reusing any existing path.
stage=$(realpath -ms -- "$stage")
if ! mkdir -- "$stage"; then
  echo "Choose a new staging directory under an existing parent: $stage" >&2
  exit 2
fi
mkdir -p -- "$build"
build=$(cd -- "$build" && pwd)
bash packaging/build-reader.sh "$build/native" "$stage"
test_home=$(mktemp -d)
trap 'rm -rf -- "$test_home"' EXIT
export HOME="$test_home" XDG_CONFIG_HOME="$test_home/config" XDG_CACHE_HOME="$test_home/cache" XDG_DATA_HOME="$test_home/data" XDG_RUNTIME_DIR="$test_home/run"
mkdir -m700 "$XDG_RUNTIME_DIR"
export KAIRNA_ENGINE="$stage/usr/libexec/kairna-engine"
export KAIRNA_BIN="$stage/usr/bin/kairna"
export KAIRNA_INTEGRATION=1 QT_QPA_PLATFORM=offscreen
export PATH="$stage/usr/bin:$PATH"
python3 tests/cli/contracts.py "$KAIRNA_BIN" "$KAIRNA_ENGINE"
for part in tray kf6-plugin manager thumbnailer kio-worker open-image; do
  cmake -S "kde/$part" -B "$build/$part" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DKDE_INSTALL_USE_QT_SYS_PATHS=ON -DBUILD_TESTING=ON
  cmake --build "$build/$part" --parallel "${JOBS:-2}"
  ctest --test-dir "$build/$part" --output-on-failure
  DESTDIR="$stage" cmake --install "$build/$part"
done
install -Dm644 man/kairna.1 "$stage/usr/share/man/man1/kairna.1"
install -Dm644 kde/mime/packages/application-x-dwarfs.xml "$stage/usr/share/mime/packages/application-x-dwarfs.xml"
install -Dm644 kde/mime/packages/application-x-cramfs.xml "$stage/usr/share/mime/packages/application-x-cramfs.xml"
install -Dm644 kde/mime/packages/application-x-udf.xml "$stage/usr/share/mime/packages/application-x-udf.xml"
install -Dm644 kde/mime/packages/application-x-erofs.xml "$stage/usr/share/mime/packages/application-x-erofs.xml"
install -Dm644 packaging/etc/kairna/config.toml "$stage/etc/kairna/config.toml"
install -Dm644 kde/tray/kairna-tray.desktop "$stage/usr/share/applications/kairna-tray.desktop"
install -Dm644 kde/tray/kairna-tray.desktop "$stage/etc/xdg/autostart/kairna-tray.desktop"
# Match the unit name produced by systemd-xdg-autostart-generator.
tray_autostart='app-kairna\x2dtray@autostart.service'
install -Dm644 kde/tray/autostart-mount-lifetime.conf \
  "$stage/usr/lib/systemd/user/$tray_autostart.d/10-mount-lifetime.conf"
mkdir -p "$stage/usr/share/dbus-1/services"
sed 's|@EXEC@|/usr/bin/kairna-tray|g' kde/tray/quest.entropy.kairna.Tray.service.in > "$stage/usr/share/dbus-1/services/quest.entropy.kairna.Tray.service"
install -Dm644 LICENSE "$stage/usr/share/licenses/kairna/LICENSE"
install -Dm644 LICENSES/CC0-1.0.txt "$stage/usr/share/licenses/kairna/CC0-1.0.txt"
install -Dm644 LICENSES/MIT.txt "$stage/usr/share/licenses/kairna/MIT.txt"
install -Dm644 THIRD_PARTY_NOTICES.md "$stage/usr/share/licenses/kairna/THIRD_PARTY_NOTICES.md"

install -Dm644 kde/mime/packages/kairna-squashfs.xml "$stage/usr/share/mime/packages/kairna-squashfs.xml"
bash packaging/document-icons.sh "$stage/usr/share/icons/hicolor"
