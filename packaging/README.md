# Packaging

## Native packages

Use Podman to build in the target distribution and test the result in a
clean container. Replace `fedora` in both commands with the target below.

| Target | Distribution | Architecture |
| --- | --- | --- |
| `fedora` | Fedora 45 | x86-64, ARM64 preview |
| `debian` | Debian 13 | x86-64 |
| `ubuntu` | Ubuntu 26.04 | x86-64 |
| `neon` | KDE neon User Edition, Ubuntu 24.04 base | x86-64 |
| `arch` | Arch Linux | x86-64 |

```sh
./packaging/container-build.sh fedora
./packaging/test-package.sh fedora
```

Artifacts are written to `build-out/<distribution>/`. The build includes the
CLI, private engine, Plasma tray, Dolphin extensions, KIO worker, thumbnailer,
MIME data, icons, configuration, manual, source and license material.

The pinned DwarFS build applies `patches/dwarfs-0.15.10-selected-directories.patch`
to preserve empty directories during selected extraction. The option defaults
to upstream behavior and is enabled only by the selected-extraction wrapper.
The build also applies `patches/dwarfs-0.15.10-extraction-names.patch` to reject
unsafe stored filename components on every extraction path.
The checksum-names patch escapes filenames in GNU checksum lists.
The build applies `patches/dwarfs-0.15.10-build-metrics.patch` for live writer
counters. The package includes these patches beside the original DwarFS source
archive.

Fedora builds use the host architecture by default. Fedora ARM64 is a preview.
The 2.1.0 candidate still requires ARM64 package qualification and native Plasma testing. `FEDORA_RELEASE` and
`FEDORA_ARCH` override build defaults without expanding the supported targets.

`./packaging/install.sh --build-only` builds for the host distribution.
`./packaging/install.sh --system` builds and tests first, then asks the
distribution package manager to install through PolicyKit.

## Release assembly

After qualifying the native x86-64 packages, standalone bundles and Fedora ARM64 preview
package, assemble and sign the release set with:

```sh
./packaging/release-artifacts.sh ./release \
  build-out/fedora-x86_64 build-out/fedora-aarch64 \
  build-out/debian build-out/ubuntu build-out/arch build-out/neon \
  build-out/portable
```

Use an empty destination and exactly one artifact per target. For a retry, use a
fresh directory. Sign both Fedora RPMs before assembling the release. The script requires the
native and standalone packages, application and dependency source archives, and
published release key. It creates `SHA256SUMS` and `SHA256SUMS.asc`. It uses GPG key
`60C38F37374C2B51BE7CA8CC698CE0575AED79AA` by default; set
`KAIRNA_SIGNING_KEY` to select another secret key explicitly. It never uses
the SSH keys configured for Git remotes.

See [CONTRIBUTING.md](../CONTRIBUTING.md) for the native
development build and release validation boundaries.

## Arch Linux

The native `.pkg.tar.zst` is written to
`build-out/arch/`; install a qualified package with `sudo pacman -U PACKAGE`.
The PKGBUILD packages the payload tested in the Arch container, including the
standalone app and desktop integration. It is not an AUR submission recipe.
Arch is a rolling target; rebuild against current repositories before release.
The missing parallel-hashmap headers come from a checksummed upstream 2.0.0
archive; their source and license are included in the package.
The complete release set requires the qualified Arch package and its extra
source archive alongside both Fedora architectures, Debian and Ubuntu.

## Standalone Kairna packages

The x86-64 Flatpak and AppImage run Kairna on Wayland. Kairna can
create images, browse and search without mounting, check integrity, and extract
all or selected files. Use a native package for mounting, Dolphin menus,
Properties, thumbnails, and the Plasma tray. The standalone packages have their
own recent-image history. Checksum manifest export and verification are
available in the native package and AppImage.

In the Debian 13 desktop build environment, run
`packaging/build-all.sh BUILD_DIR STAGE`. The parent directory must exist,
and `STAGE` must be a new path. Install `qt6-wayland`,
`qt6-xdgdesktopportal-platformtheme`, and `qt6-svg-plugins` in that environment.
Then make an AppDir there and package it on a host with Flatpak, the
`org.kde.Sdk//6.11` SDK and the `org.kde.Platform//6.11` runtime installed.

```sh
bash packaging/portable/appdir.sh STAGE NEW_APPDIR TOOLS_DIR
bash packaging/portable/package.sh NEW_APPDIR TOOLS_DIR NEW_OUTPUT_DIR
```

Use the x86-64 [linuxdeploy 1-alpha-20251107-1](https://github.com/linuxdeploy/linuxdeploy/releases/tag/1-alpha-20251107-1),
[linuxdeploy Qt plugin](https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/tag/continuous),
[appimagetool 1.9.1](https://github.com/AppImage/appimagetool/releases/tag/1.9.1),
and [type 2 runtime 20251108](https://github.com/AppImage/type2-runtime/releases/tag/20251108)
binaries in `TOOLS_DIR`. Both scripts check the pinned SHA-256 hashes in
`packaging/portable/tool-checksums.sha256` before running the tools.
The AppImage needs a compatible host system with FUSE support for direct
launch. To add the AppImage launcher and its task icon to Plasma, run the
AppImage with `--install-desktop` from the location you plan to keep it. Run
it with `--remove-desktop` to remove that launcher and icon. The Flatpak
installer registers its own launcher and task icon. The Flatpak uses the desktop file chooser portal for image and
folder access. Select an output folder when creating or extracting an image.
The bundle can be installed from a local file with no Flatpak app repository.

Before distributing the standalone bundles, qualify both on a clean desktop and
publish `kairna-VERSION-portable-dependencies.tar.xz` alongside them. This
archive contains the exact Debian source packages, their distribution patches,
and the AppImage runtime source and build instructions. The application source
archive supplies the portable build recipes. The AppDir records bundled Debian
package and source versions in `usr/share/licenses/kairna/portable-debian-sources.tsv`.
Include both bundles and all corresponding sources in the signed release manifest.

The AppImage uses KDE's portal folder picker. Host URL launchers receive the original host library and configuration environment, keeping bundled Qt libraries out of Dolphin and the web browser. The standalone Flatpak uses its desktop portals.

## KDE neon

The `neon` target builds against KDE neon User Edition on its
Ubuntu 24.04 base, using the official `plasma:user` container. This is a separate
target from Ubuntu 26.04.

The output is `build-out/neon/kairna_VERSION-1_neon24.04_amd64.deb`.
It contains the native Dolphin plugins, tray and bundled filesystem libraries.
When fmt from the base system is too old, the build links a checksummed fmt
12.1.0 statically and includes its corresponding source and license.
Container installation checks and desktop acceptance are separate gates.
If the neon archive is unreachable, the disposable build and install containers
can fetch User Edition binaries from Nanjing University or ISRC. The fallback
uses the image’s neon signing key and package priorities. Signed indexes must
be no older than the image’s index and at most 14 days old. Neither mirror
provides source indexes. The separate source archive check still runs.

Qualify on a clean neon User Edition Plasma session before each release. Testing and Unstable editions require their own qualification.
