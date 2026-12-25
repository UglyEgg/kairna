#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
set -euo pipefail
icons=$(cd -- "$(dirname -- "$0")/../kde/mime/icons" && pwd)
dest=${1:?missing hicolor directory}
# KDE can try application-x-generic in the current theme before searching
# hicolor. Use unhyphenated names for explicit MIME mappings, while retaining
# the conventional names for clients which derive them from the MIME type.
for format in dwarfs erofs squashfs; do
    name=application-x-$format
    if [[ $format == squashfs ]]; then name=application-vnd.squashfs; fi
    for size in scalable 16 22 24 32 48 64 128; do
        suffix=
        case $size in 16|22) suffix=-$size ;; esac
        dir=$dest/${size}x${size}/mimetypes
        if [[ $size == scalable ]]; then dir=$dest/scalable/mimetypes; fi
        install -Dm644 "$icons/$name$suffix.svg" "$dir/$name.svg"
        install -Dm644 "$icons/$name$suffix.svg" "$dir/kairna$format.svg"
    done
done
