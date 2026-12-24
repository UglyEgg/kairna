#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
build=$(realpath -e "${1:?reader build directory required}")
name=squashfs-tools-ng-1.3.2
archive=${KAIRNA_SQUASHFS_ARCHIVE:-"$build/$name.tar.xz"}
if [[ ! -f "$archive" && -z ${KAIRNA_SQUASHFS_ARCHIVE+x} ]]; then
    curl --fail --location --retry 3 -o "$archive.part" "https://infraroot.at/pub/squashfs/$name.tar.xz"
    mv "$archive.part" "$archive"
fi
archive=$(realpath -e "$archive")
printf '%s  %s\n' 0d907ac3e735c351e47c867fb51d94bffa3b05fb95bec01f31e848b7c44215a9 "$archive" | sha256sum --check -
src=$(mktemp -d "$build/squash.XXXXXXXX")
trap 'rm -rf -- "$src"' EXIT
tar --no-same-owner -xJf "$archive" -C "$src"
cd "$src/$name"
./configure --prefix="$build/squash" --without-tools --disable-shared --enable-static \
    --without-lzo --with-gzip --with-lz4 --with-xz --with-zstd
make -j"${JOBS:-2}" install
if [[ $# -gt 1 ]]; then
    stage=${2:?absolute staging path}
    [[ $stage = /* ]]
    install -Dm644 "$archive" "$stage/usr/share/kairna/sources/$name.tar.xz"
    notices="$stage/usr/share/licenses/kairna/libsquashfs"
    install -Dm644 COPYING.md "$notices/COPYING.md"
    cp -R licenses "$notices/"
fi
