#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
set -euo pipefail
build=$(realpath -e "${1:?reader build directory required}")
version=1.9.4
name=erofs-utils-$version
archive=${KAIRNA_EROFS_ARCHIVE:-"$build/$name.tar.gz"}
if [[ ! -f "$archive" && -z ${KAIRNA_EROFS_ARCHIVE+x} ]]; then
    curl --fail --location --retry 3 -o "$archive.part" \
        "https://codeload.github.com/erofs/erofs-utils/tar.gz/refs/tags/v$version"
    mv "$archive.part" "$archive"
fi
archive=$(realpath -e "$archive")
printf '%s  %s\n' 7d135aa2550326a5acf20f53c518aea5a8900015ce50700044e40f818c31dd80 "$archive" | sha256sum --check -
tar --no-same-owner -xzf "$archive" -C "$build"
if [[ $# -gt 1 ]]; then
    stage=${2:?absolute staging path}
    [[ $stage = /* ]]
    install -Dm644 "$archive" "$stage/usr/share/kairna/sources/$name.tar.gz"
    notices="$stage/usr/share/licenses/kairna/erofs-utils"
    install -Dm644 "$build/$name/COPYING" "$notices/COPYING"
    install -m644 "$build/$name"/LICENSES/{MIT,GPL-2.0} "$notices/"
    # Preserve the embedded copyright, BSD terms and public-domain attribution.
    install -m644 "$build/$name"/lib/{xxhash,sha256}.c "$notices/"
fi
