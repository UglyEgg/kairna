#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

cd -- "$(dirname -- "$0")/.."
destination=${1:?usage: release-artifacts.sh DESTINATION BUILD_OUTPUT...}
shift
(( $# > 0 )) || { echo "at least one build output directory is required" >&2; exit 2; }

version=$(<VERSION)
signing_key=${KAIRNA_SIGNING_KEY:-60C38F37374C2B51BE7CA8CC698CE0575AED79AA}
required=(rpm_x86 rpm_arm debian ubuntu arch neon appimage flatpak portable_source fmt phmap source upstream)
declare -A selected=()
shopt -s nullglob
for output in "$@"; do
  [[ -d "$output" ]] || { echo "not a directory: $output" >&2; exit 2; }
  for artifact in "$output"/*; do
    [[ -f "$artifact" && ! -L "$artifact" ]] || continue
    name=$(basename "$artifact")
    case "$name" in
      kairna-"$version"-*.fc45.x86_64.rpm) kind=rpm_x86 ;;
      kairna-"$version"-*.fc45.aarch64.rpm) kind=rpm_arm ;;
      kairna_"$version"-*_debian13_amd64.deb) kind=debian ;;
      kairna_"$version"-*_ubuntu26.04_amd64.deb) kind=ubuntu ;;
      kairna_"$version"-*_neon24.04_amd64.deb) kind=neon ;;
      Kairna-"$version"-x86_64.AppImage) kind=appimage ;;
      Kairna-"$version"-x86_64.flatpak) kind=flatpak ;;
      kairna-"$version"-portable-dependencies.tar.xz) kind=portable_source ;;
      fmt-12.1.0.tar.gz) kind=fmt ;;
      kairna-"$version"-source.tar.gz) kind=source ;;
      dwarfs-0.15.10.tar.xz) kind=upstream ;;
      kairna-"$version"-*-x86_64.pkg.tar.zst) kind=arch ;;
      parallel-hashmap-2.0.0.tar.gz) kind=phmap ;;
      *) continue ;;
    esac
    if [[ -n ${selected[$kind]+present} ]]; then
      echo "duplicate release target: $kind" >&2
      exit 1
    fi
    selected[$kind]=$artifact
  done
done

for kind in "${required[@]}"; do
  if [[ -z ${selected[$kind]+present} ]]; then
    echo "release set is incomplete: missing $kind" >&2
    exit 1
  fi
done

mkdir -p -- "$destination"
destination=$(realpath "$destination")
shopt -s dotglob
existing=("$destination"/*)
if (( ${#existing[@]} )); then
  echo "release destination must be empty: $destination" >&2
  exit 1
fi

manifest=(RELEASE_SIGNING_KEY.asc)
cp -- RELEASE_SIGNING_KEY.asc "$destination/"
for kind in "${required[@]}"; do
  artifact=${selected[$kind]}
  cp -- "$artifact" "$destination/"
  manifest+=("${artifact##*/}")
done
(
  cd "$destination"
  printf '%s\0' "${manifest[@]}" | LC_ALL=C sort -z | xargs -0 sha256sum -- > SHA256SUMS

  gpg --list-secret-keys "$signing_key" >/dev/null 2>&1 || {
    echo "GPG release-signing key is unavailable: $signing_key" >&2
    exit 1
  }
  gpg --yes --armor --detach-sign --local-user "$signing_key" \
    --output SHA256SUMS.asc SHA256SUMS
  gpg --verify SHA256SUMS.asc SHA256SUMS
)

printf 'Release artifacts assembled in %s\n' "$destination"
