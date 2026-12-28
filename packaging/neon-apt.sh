#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
# Used only inside disposable neon build and clean-install containers.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
# APT can treat a failed index refresh as a warning and reuse stale lists.
# Retry the entire refresh for missing Release files, not just individual URLs.
for delay in 0 30 90 180; do
    if (( delay )); then
        echo "Retrying neon package indexes in $delay seconds" >&2
        sleep "$delay"
    fi
    if timeout -k 10s 150s apt-get --error-on=any -o Acquire::Retries=1 update; then
        exit 0
    fi
done
echo "Cannot qualify KDE neon without a complete package index refresh" >&2
exit 1
