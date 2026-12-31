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

Open a filesystem image in Kairna to find a file, preview a photo or extract one
folder. With the native package you can also mount supported images as read-only
volumes in Dolphin.

**Kairna 2.1.0** adds disc images, CramFS and package inspection. Check the [releases page](https://github.com/UglyEgg/kairna/releases)
for signed packages and verification instructions.
GitHub Actions packages are development builds. See the [changelog](CHANGELOG.md)
for what’s changing and the [migration notes](#moving-from-dwarfsctl) before upgrading.

![Kairna Size Map showing how much space each folder occupies before compression](docs/screenshots/utility-contents.png)

[Overview](docs/screenshots/utility-overview.png) · [File browser](docs/screenshots/utility-files.png) · [Browsing an ISO](docs/screenshots/disc.png) · [About Kairna](docs/screenshots/about.png)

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
- **Compare.** Choose **Image → Compare With…** to see what changed, even
  across formats. Use **Verify Contents** to check file data as well as metadata.
- **Create.** Drop a folder onto Kairna or right-click it in Dolphin and
  choose **Build image**. Save outside the source folder. **Preview** builds
  a temporary image to measure its size and can take as long as creation.

The native package registers Kairna for DwarFS, SquashFS and EROFS.
In **Settings → File Associations**, choose the default application for each
file type in KDE. Only choices you change are saved. **Restore Defaults**
removes Kairna’s KDE overrides and leaves other preferences in place.
Dolphin’s inspection actions work even when another application opens the file.

When Kairna handles a file, it mounts DwarFS images by default and browses
other formats. Change this under **When opening an image** on the same page.
AppImage and Snap packages always open for inspection when you choose Kairna.
The offline handbook (**F1** by default) covers the workflows in detail.

## Supported formats

Mounting requires a native installation. Choose **Settings → File Associations**
to change which images open in Kairna on KDE Plasma.

| Format | Browse and extract | Mount read-only | Create |
| --- | :---: | :---: | :---: |
| DwarFS, SquashFS, self-contained EROFS | Yes | Yes | Yes |
| ISO 9660, UDF, CramFS v2 | Yes | Yes | — |
| Type 2 AppImage, Snap | Yes | — | — |

- **Disc images.** Open `.iso` or `.udf` files in Kairna or choose **Kairna → Inspect Disc Image…**
  in Dolphin. Kairna reads Rock Ridge and Joliet names, decompresses zisofs files
  automatically and uses the UDF tree on hybrid discs. Double-click a DwarFS,
  SquashFS or EROFS image inside a disc to browse a temporary copy (up to 8 GiB).
  Closing the nested window removes the copy.
- **CramFS.** Standard v2 images with 4 KiB pages support either byte order,
  sparse files and 512-byte boot padding. Extended block pointers are unsupported.
- **Application packages.** Use **Inspect AppImage…** or **Inspect Snap…** in
  Dolphin to examine files without running or installing the application.
  Snap interfaces and confinement are declarations from the package. Inspection
  does not establish actual permissions, safety or publisher identity.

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
