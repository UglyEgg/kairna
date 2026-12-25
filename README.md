<p align="center">
  <img src="kde/tray/resources/kairna-app.svg" width="128" alt="Kairna application icon">
</p>

<h1 align="center">Kairna</h1>

<p align="center">Filesystem image manager for KDE Plasma and Dolphin.</p>

<p align="center">
  <a href="https://github.com/UglyEgg/kairna/actions/workflows/ci.yml"><img src="https://github.com/UglyEgg/kairna/actions/workflows/ci.yml/badge.svg" alt="CI status"></a>
</p>

Kairna is a filesystem image manager for KDE Plasma, based on DwarFSctl
1.5.0. Browse DwarFS, SquashFS and EROFS images, preview photos and text,
or extract a selection without mounting.
The native installation can also mount images read-only.

To browse a self-contained `.erofs` image, open it in Kairna or drop it
onto the window. Use **Find in Image** to search by name and **Preview**
to view supported photos and text. Overview and Dolphin’s Properties dialog show image details. Size Map
shows logical file sizes, counting each hard-linked name separately and
excluding symlink targets. Use **Extract All** or select items in **Files** and
choose **Extract Selected**. With the native installation, you can also
mount the image or browse it directly in Dolphin.
Images that need separate data devices are unsupported.

To create an EROFS image, right-click a folder in Dolphin and choose
**Build image → EROFS**, or select **EROFS** in Kairna’s creation dialog.
Save the image outside the source folder. **Faster access** uses LZ4 and
is the initial default. **Balanced** and **Smaller image** use Zstandard
with different compression levels and cluster sizes. Choose **Custom**
for a one-time change. Larger clusters can save space but may make small
reads more expensive. Check which codecs the target system can read.

Use **More options → Measure image size before creating** for an exact
preview. During creation the file count and logical input total appear
after scanning. The compression ratio is provisional because the writer
buffers output. Hard-linked names count separately. Kairna creates
self-contained images with 4 KiB blocks and omits extended attributes.

To create a SquashFS image, right-click a folder in Dolphin and choose
**Build image → SquashFS**, or drop a folder onto Kairna and choose
**SquashFS** in the format selector. Save the image outside its source
folder. Choose **More options → Measure image size before creating** to
preview the result and keep the measured image without rebuilding it.

For SquashFS, start with **Balanced** (Zstandard). Choose **Faster access**
(LZ4 with smaller blocks) for frequent reads or **Smaller image** (XZ with
larger blocks) when saving space matters more than build time. Results vary
with the files. **Custom** lets you choose the codec, compression level and
block size for this image. Use legacy LZMA only if your reader supports it.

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

To explore a SquashFS image, open a `.squashfs`, `.sqfs`, `.sfs` or `.sqsh`
file in Kairna. Browse folders, press **Ctrl+F** to search by name, or select
a supported photo or text file and press **Space** to preview it. Kairna reads
gzip, XZ, LZ4, Zstandard and legacy LZMA images directly.

Choose **Extract All** or select files and folders and choose **Extract
Selected**. Kairna creates a new folder inside the destination you choose
and keeps the original paths. It leaves existing folders untouched.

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

With the native installation, choose **Mount** in Kairna or right-click
the image in Dolphin and choose **Kairna → Mount and Open**. The volume
appears in Places. To eject it, choose **Unmount** in Kairna or the
image’s Dolphin menu. You can also choose **Extract** directly in Dolphin.

SquashFS and EROFS mounts are read-only. Programs cannot run directly from the
volume. Absolute symbolic links and links containing `..` cannot be
followed. Device files and other special files cannot be opened.

In Dolphin, right-click an image and choose **Browse Without Mounting**
to open it as a read-only folder. **Properties** shows the image format,
contents, storage savings and mount state. The Plasma tray gives you quick
access to mounted images and shared settings.

The application ships the DwarFS engine it was tested with, so installation
does not require separate DwarFS command-line tools.

> Kairna is an independent project. It is not affiliated with or endorsed by
> KDE or the DwarFS project.

## Browse and compare images

Manage images in a standalone workspace, using the same engine and settings as
the Dolphin integration. Open **Kairna** from your application launcher.

**Overview** shows image statistics. **Size Map** shows how much space the
contents occupy before compression. In the native app, drag items from
**Files** into Dolphin to copy them, or right-click a file and choose
**Open in Default App**.

Use **Files** to browse folders without mounting the image. Select files or
folders, then choose **Extract Selected…**. Choose **Extract All…** for the whole
image. Both actions create a new folder inside your chosen destination and keep
the original folder paths; existing folders are never overwritten.

In **Files**, select a photo or text file and press **Space** to preview it.
Use the arrow keys to browse similar files and **Esc** to close the preview.
Kairna reads JPEG and PNG photos, plus BMP, GIF and WebP when their Qt
decoders are installed. Animated images show a single frame. Text previews
display UTF-8 files such as notes, logs and configuration files up to 256 KiB.

Press **Ctrl+F** to search filenames throughout the image. Filter by files
or folders and use **Next** and **Previous** to browse results in pages
of up to 500 matches. Select a result to reveal it in its folder or extract it.

Choose **Image → Compare With…** in Kairna, or select two local images in
Dolphin and choose **Compare Filesystem Images…**. You can compare any two
DwarFS, SquashFS or EROFS images, including mixed formats. Added and removed items are
relative to the first image. The first pass compares file information.
Choose **Verify Contents** to detect edits that leave file sizes and dates
unchanged. Filter by change, then choose which image to preview or extract
from. Selecting a folder extracts its entire contents.

When creating a DwarFS image, choose **Test compression** to see how much a
small sample shrinks. The test reads up to 8 MiB and leaves your settings
alone. Repeated files can save more space than the sample suggests. For the
actual size, choose **More options → Measure image size before creating**,
then **Preview**. This builds a temporary image and can take as long as creation.

With the native KDE integration, drag files or folders from **Files** to
Dolphin to copy them. Enable **Remember the last extraction folder** in
**Settings → General** to reuse your destination in Dolphin and Kairna.
If the saved folder is unavailable or slow to respond, the picker starts beside the image.
Turn it off to forget the folder. Drop a single folder onto Kairna to
start creating an image, or drop either image format to open it.

Switch to **Size Map** to explore folders by size. Point to a ring to see its
path and contents.

## Development builds

Kairna has no published packages yet. See [the build instructions](packaging/README.md).
Use an isolated test environment. The Dolphin plugins and image handlers
share installation paths with DwarFSctl.

## Use it

In Dolphin:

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

Open **Kairna** from the application launcher when you want to inspect
or manage several images in one place. Its Overview compares the original and
compressed sizes; Files supports browsing and selective extraction; Size Map
shows a bounded visual map of the image hierarchy.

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

## What is included

- `kairna`, the public CLI and configuration service
- a private engine built from pinned DwarFS 0.15.10 source
- Dolphin file actions and a Properties page
- read-only `kairna:` browsing through KIO
- a Plasma tray application and D-Bus mount service
- Kairna, an optional standalone workspace with exact compression and
  bounded Content Rings views for managing several images
- MIME identification, icons and thumbnails for `.dwarfs` files

Images and mounted volumes are read-only. Extract files to a normal directory
before editing them. Browsing through `kairna:` does not show modification times;
mount the image when those timestamps matter.

## Build and contribute

The supported build uses Podman to create and test a native package for one of
the target distributions:

```sh
./packaging/container-build.sh fedora   # or debian, ubuntu, arch
```

See [CONTRIBUTING.md](CONTRIBUTING.md) for the architecture, development build,
tests and contribution expectations. The stable mount-service interface is
documented in [docs/DBUS_API.md](docs/DBUS_API.md).

## Security and licensing

Report vulnerabilities through GitHub's private
[security advisory form](https://github.com/UglyEgg/kairna/security/advisories/new).

Kairna is licensed under GPL-3.0-or-later. Packages include the corresponding
application and pinned DwarFS source, along with third-party notices. See
[LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Use of AI

I lead the engineering work on Kairna and make the design and release
decisions. I use AI coding assistants to help write and review code, develop
tests, and draft documentation. I decide what ships and take responsibility for
each release.

Copyright © 2026 Richard Majewski.
