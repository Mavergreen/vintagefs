#!/bin/sh
# platform: host-agnostic
# usage: hfsutils.sh fetch DIR   fetches hfsutils at its pin (components/hfsutils/{url,version,sha256}) into DIR/hfsutils,
#                                unpacked afresh and patched with patches/hfsutils/*.patch
#        hfsutils.sh flags       prints shell assignments VF_HFS_INC, VF_HFS_CFLAGS and VF_HFS_SRCS (libhfs), and
#                                VF_HFSCK_CFLAGS, VF_HFSCK_LIB_SRCS and VF_HFSCK_UTIL (hfsck's checks without its main,
#                                for src/hfs/check.c), fetching into
#                                $MAVERICKS_BUILD_ROOT/vintagefs-src first when the pins or patches changed
# spec: DETAILS.md -- SPDX-License-Identifier: GPL-2.0-or-later
set -eu
R="$(cd "$(dirname "$0")/.." && pwd)"
MAVERICKS_ROOT="$R"; export MAVERICKS_ROOT
. "$R/build/lib.sh"
C="$R/components/hfsutils"
fetch() {
  d="$1"; mkdir -p "$d"
  . "$SHIPYARD_SCRIPTS/mavericks_fetch.sh"
  t="hfsutils-$(cat "$C/version").tar.gz"
  shipyard_fetch_verified "$(cat "$C/url")" "$(cat "$C/sha256")" "$d" "$t" >&2
  rm -rf "${d:?}/hfsutils"; mkdir "$d/hfsutils"
  tar -xzf "$d/$t" -C "$d/hfsutils" --strip-components 1
  if ls "$R/patches/hfsutils/"*.patch >/dev/null 2>&1; then sh "$SHIPYARD_SCRIPTS/apply_patches.sh" "$d/hfsutils" "$R/patches/hfsutils" >&2; fi
  # platform: hfsutils' configure only probes for headers and functions every supported host has (10.9, macOS, Linux),
  #           so a fixed config.h replaces it
  mkdir -p "$d/hfsutils/vintagefs-config"
  printf '#define STDC_HEADERS 1\n#define HAVE_MKTIME 1\n#define HAVE_FCNTL_H 1\n#define HAVE_UNISTD_H 1\n#define HAVE_SETREUID 1\n#define HAVE_STRDUP 1\n#define HAVE_STRERROR 1\n#define HAVE_STRSTR 1\n#define HAVE_STRTOL 1\n' \
    > "$d/hfsutils/vintagefs-config/config.h"
}
case "${1:-}" in
  fetch) [ $# -eq 2 ] || { echo "usage: hfsutils.sh fetch DIR" >&2; exit 2; }; fetch "$2" ;;
  flags)
    S="$MAVERICKS_BUILD_ROOT/vintagefs-src"
    v="$(cat "$C"/* "$R"/patches/hfsutils/*.patch 2>/dev/null | cksum | cut -d' ' -f1)"
    # platform: set -e does not reach a command inside an || list, so a fetch that fails must stop this by hand, or the
    #           half-patched tree would be stamped as current
    if [ "$(cat "$S/.hfsutils-pins" 2>/dev/null || :)" != "$v" ]; then
      rm -f "$S/.hfsutils-pins"
      fetch "$S"
      echo "$v" > "$S/.hfsutils-pins"
    fi
    H="$S/hfsutils"; L="$H/libhfs"
    srcs="$L/os/unix.c"
    for f in block btree data file hfs low medium node record version volume; do srcs="$srcs $L/$f.c"; done
    lib=""
    for f in ck_btree ck_mdb ck_volume hfsck; do lib="$lib $H/hfsck/$f.c"; done
    printf "VF_HFS_INC='%s'\nVF_HFS_CFLAGS='%s'\nVF_HFS_SRCS='%s'\nVF_HFSCK_CFLAGS='%s'\n" \
      "$L" "-DHAVE_CONFIG_H -I$H/vintagefs-config -I$L" "$srcs" "-I$H/hfsck -I$H"
    printf "VF_HFSCK_LIB_SRCS='%s'\nVF_HFSCK_UTIL='%s'\n" "$lib" "$H/hfsck/util.c" ;;
  *) echo "usage: hfsutils.sh fetch DIR | flags" >&2; exit 2 ;;
esac
