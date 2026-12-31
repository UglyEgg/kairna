# Third-party notices

The EROFS reader and writer use selected sources from erofs-utils 1.9.4
(https://github.com/erofs/erofs-utils/tree/v1.9.4), under the MIT,
BSD-2-Clause and Unlicense terms. We select MIT for the dual-licensed
library sources and BSD-2-Clause for Yann Collet’s xxHash implementation.
The SHA-256 implementation is marked Unlicense and credits Tom St Denis. The writer excludes the optional blob
store and its hash map. The archive in /usr/share/kairna/sources/
contains the original copyright and license notices, including those for
unused components. See /usr/share/licenses/kairna/erofs-utils/ and
cpp/reader/erofs.cmake for the license texts and build selection.

Kairna embeds libsquashfs from squashfs-tools-ng 1.3.2 (LGPL-3.0-or-later,
with BSD-2-Clause and MIT components). The source archive from
https://infraroot.at/pub/squashfs/squashfs-tools-ng-1.3.2.tar.xz is included
in /usr/share/kairna/sources/ and the license texts and notices are in
/usr/share/licenses/kairna/libsquashfs/.


KDE neon builds may include a static copy of fmt 12.1.0 (MIT) when the system
fmt is older than the pinned DwarFS engine requires. These packages include
the fmt license and source archive alongside the DwarFS source material.

The private C++ engine embeds checksum-pinned DwarFS 0.15.10. Its exact release
source archive and the local extractor patches are shipped in
`/usr/share/kairna/sources/`; copyright and
license texts are in `/usr/share/licenses/kairna/`. See
`CONTRIBUTING.md` for the source and redistribution boundary. The download URL
and integrity pin are recorded in `packaging/build-reader.sh`. The patches add
an opt-in extractor option to preserve selected empty directories and reject
unsafe stored filename components before extraction writes begin.

DwarFS common, reader, decompressor and extractor libraries are MIT-licensed.
Writer/rewrite and relevant tool code are GPL-3.0-or-later. The combined
application is GPL-3.0-or-later. Bundled upstream components include ricepp, FSST
and frozen/Thrift; retain their per-file notices and licenses in the source
archive. Release bundles include corresponding application source and scripts.

Header dependencies include Boost, nlohmann JSON, range-v3, parallel-hashmap,
utf8cpp and toml++. Their distribution notices are collected in the package.
Qt 6 and KDE Frameworks 6 are shared distribution dependencies with their
respective LGPL/GPL/MIT terms. Compression libraries, OpenSSL, libarchive, libisofs, libyaml,
libfuse and coreutils are also supplied by the distribution, with its copyright
and source packages. The app does not ship external DwarFS executables.

Native packages use the distribution's libudfread except on Arch Linux.
The Arch package links VideoLAN libudfread 1.2.0 (LGPL-2.1-or-later)
statically and includes the source in /usr/share/kairna/sources and the
license in /usr/share/licenses/kairna/libudfread.

Standalone Flatpak and AppImage editions bundle their Qt, KDE and supporting
shared libraries. Their distribution copyright notices and exact Debian
package/source versions are included in the app. Matching Debian source
packages, patches and the AppImage type 2 runtime source are published as
`kairna-VERSION-portable-dependencies.tar.xz` beside the downloads. The
runtime includes MIT-licensed code and static dependencies with their own
terms, including LGPL-licensed libfuse. Its sources, patch and build recipe
are included so the runtime can be rebuilt and relinked.

The two local extractor patches retain the MIT terms of the upstream files
they modify. The build metrics and checksum patches use GPL-3.0-or-later. The Kairna AppStream metadata is dedicated under CC0-1.0.

Richard Majewski directed the Kairna visual identity. OpenAI Codex assisted
with image generation and SVG artwork for the application and document icons.
The homepage, repository and license shortcuts use images generated in Codex.

DwarFS is a separate project by Marcus Holland-Moritz and contributors. This
independent application is not affiliated with KDE or the filesystem projects.
