#!/bin/sh
# platform: host-agnostic
# usage: macfuse.sh flags    prints the shell assignment VF_FUSE_CFLAGS for building against the libfuse 3 headers
#                            of Mavergreen macFUSE at components/macfuse/version, whose pkg it fetches (verified against
#                            the release's SHA256SUMS) into $MAVERICKS_BUILD_ROOT/vintagefs-macfuse-VERSION first
#        Compile time only: at run time the mount loads the installed /usr/local/lib/libfuse3.4.dylib (src/fs/fuse_ops.c).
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
    printf "VF_FUSE_CFLAGS='%s'\n" "-I$F/include/fuse3 -DFUSE_USE_VERSION=31 -D_FILE_OFFSET_BITS=64" ;;
  *) echo "usage: macfuse.sh flags" >&2; exit 2 ;;
esac
