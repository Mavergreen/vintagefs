#!/bin/sh
# platform: host-agnostic -- builds each tests/c/test_*.c against libvimg's sources with the host's clang22 and runs it
# usage: run.sh [TEST...]   (default: every test); BUILD_DIR defaults to $MAVERICKS_BUILD_ROOT/vintagefs-tests
#        VF_SANITIZE=1 (a Mac only) builds them with ASan and UBSan
# spec: DETAILS.md -- SPDX-License-Identifier: GPL-2.0-or-later
set -eu
R="$(cd "$(dirname "$0")/../.." && pwd)"
MAVERICKS_ROOT="$R"; export MAVERICKS_ROOT
. "$R/build/lib.sh"
B="${BUILD_DIR:-$MAVERICKS_BUILD_ROOT/vintagefs-tests}"; mkdir -p "$B"
CL="$(sh "$SHIPYARD_SCRIPTS/fetch_clang22.sh" "$R/components/clang22" 2>/dev/null)"
case "$(uname -s):${VF_SANITIZE:-0}" in
  # platform: clang22-cross targets 10.9 by default; tests run natively on the Mac's own arch (no Rosetta).
  #           The test binaries never ship.
  Darwin:0) CC="$CL/bin/clang --no-default-config --target=arm64-apple-macos11 -isysroot $(sh "$SHIPYARD_SCRIPTS/fetch_sdk.sh" --arch arm64) -fuse-ld=lld" ;;
  # platform: clang22 ships no sanitizer runtimes on any host, so VF_SANITIZE=1 takes Apple's clang (INGREDIENTS.md)
  Darwin:1) CC="/usr/bin/clang -fsanitize=address,undefined -fno-sanitize-recover=undefined" ;;
  # platform: clang22's clang.cfg targets Darwin and its Linux archive carries no Linux compiler-rt, so a Linux test
  #           build sets its own target and links the system's libgcc (and its crt and libc) with lld
  *:0) CC="$CL/bin/clang --no-default-config --target=x86_64-linux-gnu -fuse-ld=lld --rtlib=libgcc --unwindlib=libgcc" ;;
  *) echo "run.sh: VF_SANITIZE=1 needs a Mac: clang22 ships no sanitizer runtimes" >&2; exit 2 ;;
esac
SRCS="$(ls "$R"/src/*.c "$R"/src/hfs/*.c 2>/dev/null || :)"
eval "$(sh "$R/build/hfsutils.sh" flags)"
# platform: libhfs and hfsck are hfsutils' 1998 C, built as upstream wrote it: their warnings off, never -Werror
H="$B/libhfs"; mkdir -p "$H"; HOBJS=""
for s in $VF_HFS_SRCS; do
  o="$H/$(basename "$s" .c).o"
  # shellcheck disable=SC2086
  $CC -std=gnu99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -w -g -O1 $VF_HFS_CFLAGS -c "$s" -o "$o"; HOBJS="$HOBJS $o"
done
for s in $VF_HFSCK_LIB_SRCS; do
  o="$H/$(basename "$s" .c).o"
  # shellcheck disable=SC2086
  $CC -std=gnu99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -w -g -O1 $VF_HFSCK_CFLAGS $VF_HFS_CFLAGS -c "$s" -o "$o"; CKOBJS="${CKOBJS:-} $o"
done
# spec: src/hfs/check.c -- hfsck's own ask() is renamed out of the way, so check.c's counts what the checks find
# shellcheck disable=SC2086
$CC -std=gnu99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -w -g -O1 $VF_HFSCK_CFLAGS $VF_HFS_CFLAGS -Dask=vf_hfsck_unused_ask \
  -c "$VF_HFSCK_UTIL" -o "$H/ck_util.o"; CKOBJS="$CKOBJS $H/ck_util.o"
tests="$*"; [ -n "$tests" ] || tests="$(cd "$R/tests/c" && ls test_*.c | sed 's/\.c$//')"
fail=0
for t in $tests; do
  # shellcheck disable=SC2086
  if $CC -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -g -O1 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
       -I"$R/src" -I"$VF_HFS_INC" "$R/tests/c/$t.c" $SRCS $HOBJS $CKOBJS -lpthread -o "$B/$t" 2> "$B/$t.build.log"; then
    "$B/$t" "$R/tests/fixtures" || fail=1
  else
    cat "$B/$t.build.log" >&2; echo "FAIL: $t did not build" >&2; fail=1
  fi
done
exit $fail
