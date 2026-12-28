#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
# Only for disposable neon User Edition build and clean-install containers.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sources=/etc/apt/sources.list.d/neon.sources
lists=/var/lib/apt/lists
prefs=/etc/apt/preferences.d

refresh() {
    timeout -k 10s 240s apt-get --error-on=any -o Acquire::Retries=1 update 2>&1 | tee "$work/update"
}

# Remember the newest signed index shipped or fetched for this container.
minimum=0
remember_date() {
    local index stamp
    for index in "$lists"/archive.neon.kde.org_user_dists_noble_{InRelease,Release}; do
        [[ -f "$index" ]] || continue
        stamp=$(date -ud "$(grep '^Date: ' "$index" | cut -c7-)" +%s)
        if (( stamp > minimum )); then minimum=$stamp; fi
    done
}
remember_date
for delay in 0 30; do
    sleep "$delay"
    if refresh; then exit 0; fi
    if grep -Eqi 'NO_PUBKEY|BADSIG|EXPKEYSIG|invalid signature|not signed|hash sum mismatch|expired|not valid yet' "$work/update"; then
        exit 1
    fi
    remember_date
done

# Only switch for a neon transport failure. Never override authentication errors.
grep -Ei -A2 '^Err:[0-9]+ https?://archive\.neon\.kde\.org/user ' "$work/update" |
    grep -Ei ' 5[0-9]{2} |timed out|temporary failure|could not (resolve|connect)|connection failed' >/dev/null
# Refuse unexpected source layouts. Preserve the image's own Signed-By keyring.
cat >"$work/expected" <<'END'
Types: deb deb-src
URIs: http://archive.neon.kde.org/user
Suites: noble
Components: main
Signed-By: /etc/apt/keyrings/neon-archive-keyring.asc
END
diff -u "$work/expected" "$sources"

# Mirrors carry binaries only. No job consumes deb-src. APT enforces the
# upstream signature and any earlier expiry, with a 14-day upper limit.
for host in mirrors.nju.edu.cn fast-mirror.isrc.ac.cn; do
    echo "Trying signed neon User Edition binary indexes from $host"
    sed -e 's/^Types: deb deb-src$/Types: deb/' \
        -e "s|^URIs: .*|URIs: https://$host/kde-neon/user|" "$work/expected" >"$sources"
    echo 'Valid-Until-Max: 1209600' >>"$sources"
    if ! refresh; then continue; fi
    prefix="$lists/${host}_kde-neon_user_dists_noble"
    index="${prefix}_InRelease"
    grep -Fxq 'Label: KDE neon - User Edition' "$index"
    grep -Fxq 'Origin: user noble' "$index"
    grep -Fxq 'Codename: noble' "$index"
    stamp=$(date -ud "$(grep '^Date: ' "$index" | cut -c7-)" +%s)
    if (( stamp < minimum )); then continue; fi

    # The update hook symlinks overrides to the signed index. Replace the
    # symlink with a translated copy, leaving the authenticated lists intact.
    test "$(readlink "$prefs/99-noble-overrides")" = "${prefix}_main_neon_pins"
    for file in "$prefs"/*; do
        if grep -Fxq 'Pin: origin "archive.neon.kde.org"' "$file"; then
            sed -i "s/^Pin: origin \"archive\\.neon\\.kde\\.org\"$/Pin: origin \"$host\"/" "$file"
        fi
    done
    grep -Fxq "Pin: origin \"$host\"" "$prefs/99-noble-overrides"
    exit 0
done
echo "Cannot qualify KDE neon without fresh authenticated package indexes" >&2
exit 1
