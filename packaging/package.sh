#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Package an already tested staging tree on its matching distribution.
set -euo pipefail
stage=$(realpath "${1:?usage: package.sh STAGING_DIR OUTPUT_DIR}")
mkdir -p "${2:?output directory required}"
out=$(realpath "$2")
. /etc/os-release
version=$(cat "$(dirname "$0")/../VERSION")
if [[ "$ID" == fedora ]]; then
  work=$(mktemp -d)
  trap 'rm -rf "$work"' EXIT
  mkdir -p "$work"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}
  cat > "$work/SPECS/package.spec" <<SPEC
Name: kairna
Version: $version
Release: 1%{?dist}
Summary: Kairna filesystem image manager for KDE Plasma
License: GPL-3.0-or-later AND MIT AND BSL-1.0 AND Apache-2.0 AND CC0-1.0 AND LGPL-3.0-or-later AND BSD-2-Clause AND Unlicense
URL: https://github.com/UglyEgg/kairna
Provides: bundled(erofs-utils) = 1.9.4
Provides: bundled(libsquashfs) = 1.3.2
Provides: bundled(dwarfs) = 0.15.10
Conflicts: dwarfs-dolphin, dwarfsctl, dwarfsctl-integration
Requires: fuse3, coreutils, shared-mime-info, desktop-file-utils, qt6-qtwayland, dbus-daemon
Recommends: dolphin
%description
Manage DwarFS, SquashFS and EROFS images with Dolphin, KIO and the Plasma tray.
%prep
%build
%install
mkdir -p %{buildroot}
cp -a $stage/. %{buildroot}/
chown -R root:root %{buildroot}
%files
/usr/bin/*
/usr/libexec/kairna-engine
/usr/lib*/qt6/plugins/*
/usr/lib/systemd/user/*
/usr/share/*
%config(noreplace) /etc/kairna/config.toml
/etc/xdg/autostart/kairna-tray.desktop
%changelog
* Wed Dec 30 2026 Richard Majewski <uglyegg@entropy.quest> - 2.1.0-1
- Browse ISO 9660, UDF and CramFS images and inspect AppImage and Snap packages.
* Sat Dec 26 2026 Richard Majewski <uglyegg@entropy.quest> - 2.0.0-1
- Introduce Kairna with DwarFS, SquashFS and EROFS support.
* Sat Nov 14 2026 UglyEgg <uglyegg@users.noreply.github.com> - 0.13.0-1
- First public DwarFSctl release.
SPEC
  rpmbuild -bb --define "_topdir $work" --define '_build_id_links none' --define 'debug_package %{nil}' "$work/SPECS/package.spec"
  find "$work/RPMS" -name '*.rpm' -exec cp '{}' "$out/" \;
else
  [[ "$ID" == debian || "$ID" == ubuntu || "$ID" == neon ]] || { echo 'Supported: Fedora, Debian, Ubuntu, KDE neon' >&2; exit 2; }
  work=$(mktemp -d)
  trap 'rm -rf "$work"' EXIT
  cp -a "$stage" "$work/payload"
  install -Dm644 "$(dirname "$0")/debian/copyright" "$work/payload/usr/share/doc/kairna/copyright"
  mkdir -p "$work/debian" "$work/payload/DEBIAN"
  cat > "$work/debian/control" <<CTRL
Source: kairna
Section: utils
Priority: optional
Maintainer: UglyEgg <uglyegg@users.noreply.github.com>
Homepage: https://github.com/UglyEgg/kairna
Vcs-Git: https://github.com/UglyEgg/kairna.git

Package: kairna
Architecture: any
Description: Kairna filesystem image manager for KDE Plasma
CTRL
  binaries=()
  while IFS= read -r -d '' file; do
    file_magic=$(od -An -tx1 -N4 "$file")
    if [[ "$file_magic" == ' 7f 45 4c 46' ]]; then binaries+=("-e$file"); fi
  done < <(find "$work/payload/usr" -type f -print0)
  deps=$(cd "$work" && dpkg-shlibdeps -O "${binaries[@]}" | sed -n 's/^shlibs:Depends=//p')
  [[ -n "$deps" ]] || { echo 'No shared-library dependencies found' >&2; exit 1; }
  arch=$(dpkg --print-architecture)
  checksum_tools=coreutils
  if [[ $ID == ubuntu && $VERSION_ID == 26.04 ]]; then
    checksum_tools="coreutils, gnu-coreutils"
  fi
  cat > "$work/payload/DEBIAN/control" <<CTRL
Package: kairna
Version: $version-1+$ID$VERSION_ID
Section: utils
Priority: optional
Architecture: $arch
Maintainer: UglyEgg <uglyegg@users.noreply.github.com>
Homepage: https://github.com/UglyEgg/kairna
Depends: $deps, fuse3, $checksum_tools, shared-mime-info, desktop-file-utils, qt6-qpa-plugins, qt6-wayland, dbus-daemon
Conflicts: dwarfs-dolphin, dwarfsctl, dwarfsctl-integration
Recommends: dolphin
Description: Kairna filesystem image manager for KDE Plasma
 Manage DwarFS, SquashFS and EROFS images with Dolphin, KIO and the Plasma tray.
CTRL
  echo /etc/kairna/config.toml > "$work/payload/DEBIAN/conffiles"
  dpkg-deb --root-owner-group --build "$work/payload" "$out/kairna_${version}-1_${ID}${VERSION_ID}_${arch}.deb"
fi

bash "$(dirname "$0")/source-release.sh" "$out"
cp "$stage/usr/share/kairna/sources/dwarfs-0.15.10.tar.xz" "$out/"
if [[ -f "$stage/usr/share/kairna/sources/fmt-12.1.0.tar.gz" ]]; then
  cp "$stage/usr/share/kairna/sources/fmt-12.1.0.tar.gz" "$out/"
fi
