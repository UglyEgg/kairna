<p align="center">
  <img src="kde/tray/resources/kairna-app.svg" width="128" alt="Kairna application icon">
</p>

<h1 align="center">Kairna</h1>

<p align="center">Filesystem image manager for KDE Plasma and Dolphin.</p>

<p align="center">
  <a href="https://github.com/UglyEgg/kairna/actions/workflows/ci.yml"><img src="https://github.com/UglyEgg/kairna/actions/workflows/ci.yml/badge.svg" alt="CI status"></a>
</p>

Kairna opens **DwarFS, SquashFS and EROFS** images. Find a document, preview
a photo or extract a folder without mounting anything. To use the entire
image as a read-only volume, open it in Dolphin with the native package.

![Kairna Size Map showing the folders in a field survey](docs/screenshots/utility-contents.png)

## Getting started

Kairna 2.0.0 is in development. See the [build instructions](packaging/README.md)
for Fedora, Debian, Ubuntu, KDE neon and Arch Linux.

| Edition | What you can do |
| --- | --- |
| Native package | Manage images in Kairna, mount volumes in Dolphin, use the Properties page, thumbnails and Plasma tray |
| AppImage or Flatpak | Create, browse, search, preview, verify and extract images in a standalone Wayland application |

For checksum lists, use the native package or AppImage. Each standalone
edition keeps separate recent images.

By default, **F1** opens the offline handbook. **Help → What’s New in Kairna**
shows the release history. Use **Help → About Kairna → Components** to
check library versions. For the command-line version, choose **Version
Information** in the handbook.

Use **Settings → Configure Keyboard Shortcuts…** to change key bindings.
**Settings → Show Image Toolbar** restores the toolbar if you hide it.

### Moving from DwarFSctl

Your existing `.dwarfs` images need no conversion. Existing `dwarfs:`
bookmarks still work with the native package.

1. Finish active jobs, unmount images and quit DwarFSctl and its tray.
2. Remove the old native package (`dwarfs-dolphin` on Fedora) before installing Kairna. The packages
   share Dolphin plugin paths. Keep your images and personal settings.
3. Sign out and back in to load the new plugins. Open Kairna and check
   **Settings → General** and **Image Creation**. Recreate custom profiles
   and reopen images you want in your recent list.
4. If Dolphin still asks for the old application, select **Open with Kairna**
   in the file association settings.

Kairna uses `~/.config/kairna/` by default. It leaves the old
`~/.config/dwarfs-dolphin/` settings alone. Scripts should use `kairna`
and check `kairna --help` before switching. The KDE Linux companion is
retired. KDE neon uses its own native package.

## Explore an image

Open an image in Kairna or drop it onto the window. **Overview** compares
the original and compressed sizes. **Size Map** shows logical sizes before
compression. Hard-linked names count separately and symlink targets are excluded.

[View Overview](docs/screenshots/utility-overview.png) · [View Files](docs/screenshots/utility-files.png)

Use **Files** to browse folders without mounting the image. Select files or
folders, then choose **Extract Selected…**. Choose **Extract All…** for the whole
image. Both actions create a new folder inside your chosen destination and keep
the original folder paths; existing folders are never overwritten.

In **Files**, select a photo or text file and press **Space** to preview it.
Use the arrow keys to browse similar files and **Esc** to close the preview.
Kairna reads JPEG and PNG photos, plus BMP, GIF and WebP when their Qt
decoders are installed. Animated images show a single frame. Text previews
display UTF-8 files such as notes, logs and configuration files up to 256 KiB.

Choose **Image → Find in Image** (default **Ctrl+F**) to search filenames throughout the image. Filter by files
or folders and use **Next** and **Previous** to browse results in pages
of up to 500 matches. Select a result to reveal it in its folder or extract it.

Choose **Image → Compare With…** in Kairna, or select two local images in
Dolphin and choose **Compare Filesystem Images…**. You can compare any two
DwarFS, SquashFS or EROFS images, including mixed formats. Added and removed items are
relative to the first image. The first pass compares file information.
Choose **Verify Contents** to detect edits that leave file sizes and dates
unchanged. Filter by change, then choose which image to preview or extract
from. Selecting a folder extracts its entire contents.

With the native KDE integration, drag files or folders from **Files** to
Dolphin to copy them. Enable **Remember the last extraction folder** in
**Settings → General** to reuse your destination in Dolphin and Kairna.
If the saved folder is unavailable or slow to respond, the picker starts beside the image.
Turn it off to forget the folder. Drop a single folder onto Kairna to
start creating an image, or drop an image to open it.

## Create an image

Drop a folder onto Kairna or choose **Build image** in Dolphin. Select
the format your destination supports and save outside the source folder.

- **DwarFS** can save space when files share content. Use **Test compression**
  to sample up to 8 MiB without changing the selected settings.
- **SquashFS** starts with Balanced (Zstandard). Faster access uses LZ4
  and Smaller image uses XZ. Use legacy LZMA only with compatible readers.
- **EROFS** starts with Faster access (LZ4). Balanced and Smaller image
  use Zstandard. Kairna writes self-contained images with 4 KiB blocks.
  Images requiring separate data devices are unsupported.

Choose **More options → Measure image size before creating**, then **Preview**
to build a temporary image. This can take as long as creating the image.
You can keep the measured result without rebuilding it.

Choose **Save as Profile** to reuse custom settings. In **Settings → Image
Creation**, choose a separate default for each format. Both Dolphin and
Kairna use these defaults.

Enable **Advanced User** on that page to manage profiles for each format.
In **Manage EROFS Profiles** or **Manage SquashFS Profiles**, select a saved profile to edit
it or choose **New profile**. Profile changes take effect immediately.
To remove the active default, choose a different default and save Settings
first.

For SquashFS and EROFS, **Automatic** looks at file types and sizes. It favors Faster access for
folders dominated by already-compressed media and Balanced otherwise.
For SquashFS, use **Test compression** to compare the savings from these two presets
on up to 8 MiB of actual data. The test leaves the selection unchanged.
For the exact size with your chosen settings, use **Preview**.

After scanning, the progress window shows file totals, bytes
read and written, and a provisional compression ratio. Cancel before saving
to discard the unfinished image and leave any existing image untouched.

Regular files, folders, symbolic links and hard links to files are supported.
Special files stop creation. Extended attributes, including SELinux labels
and ACLs, are omitted. Use these images for sharing files rather than as
complete system backups.

## Extraction and verification

SquashFS and EROFS extraction is for personal copies. Files are private to you and
retain the owner executable bit. Empty directories and simple relative
symbolic links are preserved. Absolute links, links containing `..` and
special files stop the extraction without publishing a partial folder.
Kairna restores modification times for extracted entries and preserves
hard links between selected regular files. Parent folders created just to
hold a selection get fresh timestamps. Ownership and extended attributes
are omitted.

For SquashFS and EROFS, **Verify** checks the directory tree and reads every regular
file. For EROFS it also checks the superblock checksum when present.
This can reveal damaged metadata or unreadable data. A readable
file can still contain changed bytes. Use a trusted checksum list to
check an extracted copy against the original.

In **Checksums**, export a SHA-256 or SHA-512 list for regular files in
DwarFS, SquashFS or EROFS. SHA-512/256 is also available for export only. To check your extracted copy, select the list and the folder
containing the extracted files. Only files named in the list are checked. Malformed records fail verification.

SquashFS and EROFS mounts are read-only. Programs cannot run directly from the
volume. Absolute symbolic links and links containing `..` cannot be
followed. Device files and other special files cannot be opened.

## Dolphin and Plasma

- Right-click a folder and choose **Build image → DwarFS**, **SquashFS** or **EROFS**.
- By default, opening a DwarFS image mounts it and opens Dolphin. SquashFS and
  EROFS images open in Kairna without mounting. In **Settings → General → When
  opening an image**, choose a single behavior for all three formats. This
  applies when **Open with Kairna** handles the file. Your explicit desktop
  file associations take precedence.
- Browse an image without mounting it through its `kairna:` location.
  Existing `dwarfs:` bookmarks still work.
- Open **Properties** and choose the image format tab for contents, compression and mount state.
- Right-click an image and choose **Kairna** to extract it or check its integrity.
- Open tray **Settings…** to choose creation and mount behavior.

Kairna and the tray share recent-image history and its limit in Settings.
Kairna’s Overview and Dolphin Properties show the latest integrity check.
**View History…** in Overview shows up to five completed checks and the last
interrupted attempt. A check tests for damage, not who created the image.
Forgetting an image also removes its checks. Turning history off clears these
records and keeps currently open images usable. Unavailable images stay
in the list with **Locate Image…**; **Show Image in Folder** reveals the source
file. Removing entries or clearing history never deletes images or unmounts
volumes.

Creation, extraction and checks show progress and elapsed time in their own
window. Cancel waits for cleanup before reporting cancellation; closing the
window requests cancellation and waits before closing. Mount operations show
their result but cannot be cancelled once dispatched.

## Command line

The command-line interface exposes the same engine for scripts:

```sh
kairna build ./folder --output ./archive.dwarfs
kairna build ./folder --format squashfs --output ./archive.squashfs --squash-profile fast
kairna status ./archive.dwarfs
kairna mount ./archive.dwarfs
kairna extract ./archive.dwarfs ./restored
# Extract just one folder, keeping its archive-relative path:
kairna extract ./archive.dwarfs ./selected --path /Documents
kairna unmount ./archive.dwarfs
```

Run `man kairna` for command arguments and the compatibility policy. Use
`kairna --help` for the command list.

## Build and contribute

The supported build uses Podman to create and test a native package for one of
the target distributions:

```sh
./packaging/container-build.sh fedora   # or debian, ubuntu, neon, arch
```

See [CONTRIBUTING.md](CONTRIBUTING.md) for the architecture, development build,
tests and contribution expectations. The stable mount-service interface is
documented in [docs/DBUS_API.md](docs/DBUS_API.md).

## Security and licensing

Report vulnerabilities through GitHub's private
[security advisory form](https://github.com/UglyEgg/kairna/security/advisories/new).

Kairna is licensed under GPL-3.0-or-later. Packages include the corresponding
source for the bundled filesystem libraries and third-party notices. See
[LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Use of AI

I lead the engineering work on Kairna and make the design and release
decisions. I use AI coding assistants to help write and review code, develop
tests, and draft documentation. I decide what ships and take responsibility for
each release.

Copyright © 2026 Richard Majewski.

Kairna is an independent project. It has no affiliation with or endorsement
from KDE or the upstream filesystem projects.
