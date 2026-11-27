# Build ingredients

Everything baked into the shipped plug-in, and how a change to it reaches a release. This repo is its
own upstream: the plug-in and libvimg are Mavergreen code, versioned `YYYYMMDD.N`.

| Ingredient | Pinned in | On a bump |
|---|---|---|
| clang22, the compiler and linker | `components/clang22/version`, `components/clang22/linux-sha256` | ✅ Renovate (`github-releases`); the PR says how to move `linux-sha256`. A new release |
| The ADC decoder, `src/adc.c`, Mavergreen code copied from dmg-codecs's `src/adc.c` | this repo | ❌ untrackable as yet: a hand copy; a fix to either copy is made to both, until the two products share a home for it (a library in shipyard or Recaulk) |
| libhfs, from hfsutils 3.2.6 (Robert Leslie, GPL-2.0-or-later), with `patches/hfsutils/*.patch` | `components/hfsutils/url`, `components/hfsutils/version`, `components/hfsutils/sha256` | ❌ untrackable: ftp.mars.org has no Renovate datasource, and upstream has not released since 1998, so fixes are this repo's patches. Exit: a tracked mirror, or a family home for libhfs if another product needs it |
| Mavergreen macFUSE's libfuse 3 headers, for the mount tool | `components/macfuse/version` | ✅ Renovate (`github-releases`). Compile time only: at run time the mount loads the installed `/usr/local/lib/libfuse3.4.dylib` (root only when it is root's alone: src/fs/fuse_ops.c), and the pkg's preinstall requires at least this version (`--requires macfuse>=`). A new release |
| MacOSX10.9 SDK, stevedore, packaging helpers | `Mavergreen/shipyard@v1` | ✅ Renovate's github-actions manager; `@v1` moves without a pin change |

No upstream release notes: vintagefs is its own upstream.

The Sparkle updater (`CMakeLists.txt`, built by `build/build-updater.sh`) embeds the family's pinned Sparkle
through shipyard, and is signed with the organization's key (`updater/ed25519_key.pub`).

Apple's clang (`/usr/bin/clang`) builds the host unit tests only when a developer asks for sanitizers on a Mac
(`VF_SANITIZE=1 sh tests/c/run.sh`): clang22 ships no ASan or UBSan runtime for any host. Nothing it builds is
shipped, and CI does not use it. It goes away when clang22 carries compiler-rt's sanitizer runtimes.

## Declared state

- upstream: UPSTREAM_VERSION
- clang22: components/clang22/version
- hfsutils: components/hfsutils/version
- macfuse: components/macfuse/version

## Conformance deviations

- scheme: vintagefs is its own upstream (no upstream release to repackage), so it versions itself by date as YYYYMMDD.N with no -mavericks.N axis
- install-path:Library/Plug-ins/DiskImages/VintageImages.plugin*: DiskImages.framework loads CFPlugIns only from Library/Plug-ins/DiskImages; the manifest's outside lists the bundle, so uninstall removes it
- install-path:System/Library/Filesystems/vintagefs_hfs.fs/*: DiskArbitration on 10.9 reads filesystem bundles only from /System/Library/Filesystems (linuxfs's spike found no other directory works), and runs their probe, mount and fsck programs as root; the manifest's outside lists the bundle, so uninstall removes it; exit: none, the OS's own place for filesystem bundles
- unpinned:tests/vm/paths.sh: the coexistence case checks vintagefs beside the dmg-codecs people have installed, which is its newest release; nothing ships from it. Reconsider if vintagefs ever depends on dmg-codecs
- no-standalone:vintagefs: the product is a DiskImages plug-in, not a tool to run from a folder: it works only installed root-owned in /Library/Plug-ins/DiskImages, where the pkg's receipt and manifest let uninstall remove it, so a tarball would only be a way to install it untracked
