#!/bin/sh
# platform: host-agnostic
# usage: macfuse.sh flags    prints shell assignments VF_FUSE_CFLAGS and VF_FUSE_LIBS for building against the libfuse 3
#                            of Mavergreen macFUSE at components/macfuse/version, whose pkg it fetches (verified against
#                            the release's SHA256SUMS) into $MAVERICKS_BUILD_ROOT/vintagefs-macfuse-VERSION first
#        Compile and link time only: at run time the installed /usr/local/lib/libfuse3.4.dylib serves.
# spec: DETAILS.md -- SPDX-License-Identifier: GPL-2.0-or-later
set -eu
R="$(cd "$(dirname "$0")/.." && pwd)"
MAVERICKS_ROOT="$R"; export MAVERICKS_ROOT
. "$R/build/lib.sh"
case "${1:-}" in
  flags)
    v="$(tr -d '[:space:]' < "$R/components/macfuse/version")"
    F="$MAVERICKS_BUILD_ROOT/vintagefs-macfuse-$v"
    [ -f "$F/lib/libfuse3.4.dylib" ] || sh "$SHIPYARD_SCRIPTS/fetch_product_pkg.sh" macfuse "$v" "$F" >&2
    printf "VF_FUSE_CFLAGS='%s'\nVF_FUSE_LIBS='%s'\n" "-I$F/include/fuse3 -DFUSE_USE_VERSION=31 -D_FILE_OFFSET_BITS=64" "-L$F/lib -lfuse3" ;;
  *) echo "usage: macfuse.sh flags" >&2; exit 2 ;;
esac
