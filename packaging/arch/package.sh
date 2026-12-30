#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
export KAIRNA_STAGE=$(realpath "${1:?staging directory required}")
mkdir -p "${2:?output directory required}"
out=$(realpath "$2")
install -Dm644 /tmp/libudfread-1.2.0.tar.xz "$KAIRNA_STAGE/usr/share/kairna/sources/libudfread-1.2.0.tar.xz"
install -Dm644 /tmp/libudfread-1.2.0/COPYING "$KAIRNA_STAGE/usr/share/licenses/kairna/libudfread/COPYING"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp "$repo/packaging/arch/PKGBUILD" "$work/"
version=$(<"$repo/VERSION")
sed -i "s/^pkgver=.*/pkgver=$version/" "$work/PKGBUILD"
# Boost shared library names include the full upstream version. Allow
# packaging revisions, but reject incompatible rolling-release upgrades.
boost=$(pacman -Q boost-libs)
boost=${boost#boost-libs }
boost=${boost%-*}
[[ $boost =~ ^[0-9]+([.][0-9]+)+$ ]]
sed -i "s/'boost-libs'/'boost-libs=$boost'/" "$work/PKGBUILD"
if [[ $EUID == 0 ]]; then
    chown nobody:nobody "$work"
    (cd "$work"; runuser -u nobody -- env KAIRNA_STAGE="$KAIRNA_STAGE" PACKAGER='Richard Majewski <uglyegg@users.noreply.github.com>' makepkg --nodeps --noconfirm)
else
    (cd "$work"; PACKAGER='Richard Majewski <uglyegg@users.noreply.github.com>' makepkg --nodeps --noconfirm)
fi
find "$work" -maxdepth 1 -name '*.pkg.tar.zst' -exec cp '{}' "$out/" \;
cp "$KAIRNA_STAGE/usr/share/kairna/sources/dwarfs-0.15.10.tar.xz" "$out/"
cp "$KAIRNA_STAGE/usr/share/kairna/sources/parallel-hashmap-2.0.0.tar.gz" "$out/"
