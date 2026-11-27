#!/bin/sh
# platform: macOS-only -- a macOS host with the 10.9 VM at `ssh -p 2222 localhost`: the mount tool by hand, through the
#           VM's installed Mavergreen macFUSE, on a raw classic HFS image
# usage: fs.sh   (VM_SSH overrides the ssh command)
# spec: DETAILS.md -- SPDX-License-Identifier: GPL-2.0-or-later
set -eu
R="$(cd "$(dirname "$0")/../.." && pwd)"
MAVERICKS_ROOT="$R"; export MAVERICKS_ROOT
. "$R/build/lib.sh"
B="${BUILD_DIR:-$MAVERICKS_BUILD_ROOT/vintagefs-109}"
VM_SSH="${VM_SSH:-ssh -p 2222 localhost}"
W=/var/tmp/vintagefs-fs
BUILD_DIR="$B" sh "$R/build/build.sh" fs hfsck
T="$(mktemp -d "${TMPDIR:-/tmp}/vf-fs.XXXXXX")"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/a"; cp "$B/vintagefs-fs" "$B/hfsck" "$R/tests/fixtures/dc42/raw800k.hfs" "$R/tests/vm/fs-vm.sh" "$T/a/"
# platform: 10.9's tar refuses pax headers and xattrs
( cd "$T" && COPYFILE_DISABLE=1 tar --format ustar --no-xattrs --no-mac-metadata -cf - a ) |
  $VM_SSH "rm -rf $W && mkdir -p $W && tar -xf - -C $W && cd $W/a && sh fs-vm.sh; rc=\$?; rm -rf $W; exit \$rc"
