<p align="center">
  <img src="kde/tray/resources/kairna-app.svg" width="128" alt="Kairna application icon">
</p>

<h1 align="center">Kairna</h1>

<p align="center">Filesystem image manager for KDE Plasma and Dolphin.</p>

<p align="center">
  <a href="https://github.com/UglyEgg/kairna/actions/workflows/ci.yml"><img src="https://github.com/UglyEgg/kairna/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI on main"></a>
  <a href="https://github.com/UglyEgg/kairna/actions/workflows/reuse.yml"><img src="https://github.com/UglyEgg/kairna/actions/workflows/reuse.yml/badge.svg?branch=main" alt="REUSE compliance"></a>
  <a href="https://github.com/UglyEgg/kairna/actions/workflows/codeql.yml"><img src="https://github.com/UglyEgg/kairna/actions/workflows/codeql.yml/badge.svg?branch=main" alt="CodeQL on main"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue" alt="GPL-3.0-or-later"></a>
  <a href="https://www.opendesktop.org/p/2385774/"><img src="https://img.shields.io/badge/OpenDesktop-Kairna-1d99f3" alt="Get Kairna on OpenDesktop"></a>
</p>

Kairna lets you work with **DwarFS, SquashFS and self-contained EROFS** images.
Open an image to find a file, preview a photo or extract one folder without
mounting it. Mount it read-only in Dolphin when other applications need access.

**Kairna 2.0.0 succeeds DwarFSctl.** Check the [releases page](https://github.com/UglyEgg/kairna/releases)
for signed packages and verification instructions.
GitHub Actions packages are development builds. See the [changelog](CHANGELOG.md)
for what’s changing and the [migration notes](#moving-from-dwarfsctl) before upgrading.

![Kairna Size Map showing how much space each folder occupies before compression](docs/screenshots/utility-contents.png)

[Overview](docs/screenshots/utility-overview.png) · [File browser](docs/screenshots/utility-files.png)

## Try Kairna

Use the **native package** for Dolphin actions, thumbnails, image properties,
read-only mounts and the Plasma tray. The **AppImage and Flatpak** run the
standalone manager on Wayland. Both can create, browse, compare, verify and
extract images. Checksum lists require the native package or AppImage.

To build and test a package in Podman, follow the [packaging guide](packaging/README.md).
Targets include Fedora, Debian, Ubuntu, KDE neon and Arch Linux. Fedora ARM64
is a preview pending desktop verification.

## Work with an image

- **Find and extract.** Drop an image onto Kairna. In **Files**, use
  **Find in Image** (**Ctrl+F** by default) or press **Space** to preview a file.
  **Extract Selected** keeps the original paths in a new folder.
- **Inspect a disc image.** Drop an ISO 9660 or UDF image (`.iso` or `.udf`)
  onto Kairna or use **Kairna →
  Inspect Disc Image…** in Dolphin. For hybrid images Kairna uses the UDF tree.
  Choose **Mount and Open** in the native package to share the files with
  other applications as a read-only folder. Disc creation is unsupported.
  Kairna reads Rock Ridge and Joliet names
  and decompresses zisofs files automatically when you preview or extract them.
  In **Files**, double-click a DwarFS, SquashFS or EROFS image to browse it
  in a separate window. This uses a temporary copy of the selected member
  (up to 8 GiB) in your local cache. Closing the window removes the copy.
- **Inspect CramFS.** Open a standard CramFS v2 image (`.cramfs`) in Kairna or
  choose **Kairna → Inspect CramFS…** in Dolphin. Browse, search, preview and
  extract files without mounting the image. The reader supports 4 KiB pages
  in either byte order, including sparse files and 512-byte boot padding.
  The native package can also mount these images read-only. Extended block
  pointers and CramFS creation are unsupported.
- **Compare.** Choose **Image → Compare With…** to see what changed, even
  across formats. Use **Verify Contents** to check file data as well as metadata.
- **Create.** Drop a folder onto Kairna or right-click it in Dolphin and
  choose **Build image**. Save outside the source folder. **Preview** builds
  a temporary image to measure its size and can take as long as creation.

When Kairna handles a file in Dolphin, it mounts DwarFS images by default
and opens SquashFS and EROFS images in the manager. Change this in **Settings → General**.
The offline handbook (**F1** by default) covers the workflows in detail.

<details>
<summary>What an image preserves</summary>

Creation preserves regular files, directories, symbolic links and hard links
to files. Special files stop creation. Extended attributes, ACLs and SELinux
labels are omitted, so these images are unsuitable for complete system backups.

SquashFS and EROFS extraction creates private copies, retaining modification
times and the owner executable bit. Absolute symbolic links, links containing
`..` and special files stop extraction before the destination is published.
EROFS images that require separate data devices are unsupported.

An integrity check can detect unreadable data. To check extracted files
against the originals, use a trusted checksum list. Only listed files are checked.

</details>

## Command line

```sh
kairna build ./photos --output ./photos.dwarfs
kairna status ./photos.dwarfs
kairna extract ./photos.dwarfs ./selected --path /2025
```

The example assumes a `2025` folder inside `photos`. Run `kairna --help` for
the command list or `man kairna` for options and compatibility guarantees.

## Moving from DwarFSctl

Your existing `.dwarfs` images need no conversion. Existing `dwarfs:`
bookmarks still work with the native package.

1. Finish active jobs, unmount images and quit DwarFSctl and its tray.
2. Remove the old native package (`dwarfs-dolphin` on Fedora) before installing
   Kairna. The packages share Dolphin plugin paths. Keep your images and personal settings.
3. Sign out and back in to load the new plugins. Open Kairna and check
   **Settings → General** and **Image Creation**. Recreate custom profiles
   and reopen images you want in your recent list.
4. If Dolphin still asks for the old application, select **Open with Kairna**
   in the file association settings.

Kairna uses `~/.config/kairna/` by default. It leaves the old
`~/.config/dwarfs-dolphin/` settings alone. Scripts should use `kairna`
and check `kairna --help` before switching. The KDE Linux companion is
retired. KDE neon uses its own native package.

## Related projects

[DwarFS Studio](https://retengart.github.io/dwarfs-studio-site/) is an
independent, open-source Linux app by Retengart for creating, inspecting
and comparing DwarFS images and restoring selected files. It works across
desktop environments. [Source code on GitHub](https://github.com/Retengart/dwarfs-studio).

## Contributing

Start with the [contributor guide](CONTRIBUTING.md) for the architecture,
development setup and tests. The [D-Bus reference](docs/DBUS_API.md)
describes how desktop components coordinate mounts.

Report vulnerabilities privately using the [security policy](SECURITY.md).
Kairna is licensed under [GPL-3.0-or-later](LICENSE).
See [third-party notices](THIRD_PARTY_NOTICES.md) for bundled libraries.

Kairna is an independent project, unaffiliated with KDE and the upstream
filesystem projects.

## Use of AI

I lead the engineering work on Kairna and make the design and release
decisions. I use AI coding assistants to help write and review code, develop
tests, and draft documentation. I decide what ships and take responsibility for
each release.

Copyright © 2026 Richard Majewski.
