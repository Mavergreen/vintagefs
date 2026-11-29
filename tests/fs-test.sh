#!/bin/sh
# platform: macOS-only -- hdiutil; a development Mac, unprivileged: nothing is mounted or installed
# usage: fs-test.sh
#        Builds the bundle's program natively with -DVF_FS_TEST_DROP and a stand-in for macFUSE (tests/fs/fuse_stub.c),
#        copies it under the bundle's three names, attaches classic HFS images with hdiutil -nomount (the user owns
#        the device nodes), and runs the probe (-p, -k), the checker (-q, -n, -y) and the mount role's plan.
# spec: DETAILS.md -- SPDX-License-Identifier: GPL-2.0-or-later
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"
MAVERICKS_ROOT="$R"; export MAVERICKS_ROOT
. "$R/build/lib.sh"
D="$MAVERICKS_BUILD_ROOT/vintagefs-fs-test"; rm -rf "${D:?}"; mkdir -p "$D/obj"
CL="$(sh "$SHIPYARD_SCRIPTS/fetch_clang22.sh" "$R/components/clang22" 2>/dev/null)" || exit 1
# platform: tests run natively on the Mac's own arch (no Rosetta); the test binary never ships
CC="$CL/bin/clang --no-default-config --target=arm64-apple-macos11 -isysroot $(sh "$SHIPYARD_SCRIPTS/fetch_sdk.sh" --arch arm64) -fuse-ld=lld"
eval "$(sh "$R/build/hfsutils.sh" flags)"
objs=""
for s in $VF_HFS_SRCS $VF_HFSCK_LIB_SRCS; do
  o="$D/obj/$(basename "$(dirname "$s")")-$(basename "$s" .c).o"
  # shellcheck disable=SC2086
  $CC -std=gnu99 -D_DARWIN_C_SOURCE -w -O1 $VF_HFSCK_CFLAGS $VF_HFS_CFLAGS -c "$s" -o "$o" || exit 1; objs="$objs $o"
done
# spec: src/hfs/check.c -- hfsck's own ask() is renamed out of the way, so check.c's counts what the checks find
# shellcheck disable=SC2086
$CC -std=gnu99 -D_DARWIN_C_SOURCE -w -O1 $VF_HFSCK_CFLAGS $VF_HFS_CFLAGS -Dask=vf_hfsck_unused_ask -c "$VF_HFSCK_UTIL" \
  -o "$D/obj/ck-util.o" || exit 1
# shellcheck disable=SC2086
$CC -std=c11 -D_DARWIN_C_SOURCE -O1 -Wall -Wextra -Werror -Wno-unused-parameter -DVF_FS_TEST_DROP -I"$R/src" -I"$VF_HFS_INC" \
  "$R"/src/fs/main.c "$R"/src/fs/drop.c "$R"/src/fs/ready.c "$R"/tests/fs/fuse_stub.c "$R"/src/hfs/*.c $objs "$D/obj/ck-util.o" \
  -o "$D/vintagefs-fs" || exit 1
for n in vintagefs_hfs.util fsck_vintagefs_hfs mount_vintagefs_hfs bogus.util; do cp "$D/vintagefs-fs" "$D/$n"; done

n=0 bad=0
ok() { n=$((n + 1)); if [ "$1" = 0 ]; then echo "ok $n - $2"; else echo "not ok $n - $2"; bad=1; fi; }
# platform: classic HFS keeps drAtrb at byte 1034 (bit 8, "unmounted cleanly", is its bit 0) and drCrDate at 1026
poke() { printf "$2" | dd of="$1" bs=1 seek="$3" conv=notrunc 2>/dev/null; }
cp "$R/tests/fixtures/dc42/raw800k.hfs" "$D/clean.hfs"
cp "$D/clean.hfs" "$D/dirty.hfs"; poke "$D/dirty.hfs" '\000' 1034
cp "$D/clean.hfs" "$D/bad.hfs"; poke "$D/bad.hfs" '\000\000\000\000' 1026
dd if=/dev/zero of="$D/zero.img" bs=1024 count=1024 2>/dev/null
att() { hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$D/$1" | awk 'NR == 1 { print $1 }'; }
devs=
trap 'for d in $devs; do hdiutil detach -quiet -force "$d" 2>/dev/null; done' EXIT
cp "$D/clean.hfs" "$D/locked.hfs"
c=$(att clean.hfs); y=$(att dirty.hfs); b=$(att bad.hfs); z=$(att zero.img)
l=$(hdiutil attach -nomount -readonly -imagekey diskimage-class=CRawDiskImage "$D/locked.hfs" | awk 'NR == 1 { print $1 }')
devs="$c $y $b $z $l"
echo "# attached $c $y $b $z $l"
C=${c#/dev/}; Y=${y#/dev/}; B=${b#/dev/}; Z=${z#/dev/}; L=${l#/dev/}

out=$("$D/vintagefs_hfs.util" -p "$C" removable writable); rc=$?
[ $rc = 255 ] && [ "$out" = CLASSIC ]; ok $? "-p on writable classic HFS prints the name and exits 255 (rc $rc, '$out')"
out=$("$D/vintagefs_hfs.util" -p "$C" fixed writable); rc=$?
[ $rc = 255 ]; ok $? "-p claims it on fixed media too (rc $rc)"
# platform: 10.9's DiskArbitration probes with "removable readonly" whatever the media (seen on the VM): the media decides
out=$("$D/vintagefs_hfs.util" -p "$C" removable readonly); rc=$?
[ $rc = 255 ] && [ "$out" = CLASSIC ]; ok $? "-p claims writable media though DiskArbitration says readonly (rc $rc, '$out')"
out=$("$D/vintagefs_hfs.util" -p "$L" removable writable); rc=$?
[ $rc = 254 ] && [ -z "$out" ]; ok $? "-p declines read-only media, for 10.9's own driver, though told writable (rc $rc)"
out=$("$D/vintagefs_hfs.util" -p "$Z" removable writable); rc=$?
[ $rc = 254 ] && [ -z "$out" ]; ok $? "-p declines a disk of zeros (rc $rc)"
"$D/vintagefs_hfs.util" -p "$C" removable >/dev/null; rc=$?
[ $rc = 254 ]; ok $? "-p with too few arguments exits 254 (rc $rc)"
"$D/vintagefs_hfs.util" -p "../$C" removable writable >/dev/null; rc=$?
[ $rc = 254 ]; ok $? "-p refuses a name that is no disk's (rc $rc)"
"$D/bogus.util" -p "$C" removable writable >/dev/null; rc=$?
[ $rc = 254 ]; ok $? "run under another name, it claims nothing (rc $rc)"

u1=$("$D/vintagefs_hfs.util" -k "$C"); rc=$?
u2=$("$D/vintagefs_hfs.util" -k "$C")
[ $rc = 253 ] && [ "$u1" = "$u2" ] && [ "$(printf %s "$u1" | wc -c | tr -d ' ')" = 36 ]
ok $? "-k prints the same 36-character UUID each time, no newline, exit 253 (rc $rc, '$u1')"
"$D/vintagefs_hfs.util" -k "$Z" >/dev/null; rc=$?
[ $rc = 254 ]; ok $? "-k on a disk of zeros exits 254 (rc $rc)"

"$D/fsck_vintagefs_hfs" -q "/dev/r$C" >/dev/null; rc=$?
[ $rc = 0 ]; ok $? "fsck -q on a clean volume exits 0 (rc $rc)"
"$D/fsck_vintagefs_hfs" -q "/dev/r$Y" >/dev/null; rc=$?
[ $rc = 3 ]; ok $? "fsck -q on a volume not unmounted cleanly exits 3 (rc $rc)"
"$D/fsck_vintagefs_hfs" -n "/dev/r$C" >/dev/null; rc=$?
[ $rc = 0 ]; ok $? "fsck -n on a sound volume exits 0 (rc $rc)"
"$D/fsck_vintagefs_hfs" -f -n "/dev/r$C" >/dev/null; rc=$?
[ $rc = 0 ]; ok $? "fsck takes -f and ignores it (rc $rc)"
out=$("$D/fsck_vintagefs_hfs" -n "/dev/r$B"); rc=$?
[ $rc = 8 ] && printf '%s\n' "$out" | grep -q 'creation date is unset'; ok $? "fsck -n reports a problem and exits 8 (rc $rc)"
before=$(dd if="$D/bad.hfs" bs=512 count=4 2>/dev/null | cksum)
"$D/fsck_vintagefs_hfs" -y "/dev/r$B" >/dev/null; rc=$?
[ $rc = 8 ] && [ "$(dd if="$D/bad.hfs" bs=512 count=4 2>/dev/null | cksum)" = "$before" ]
ok $? "fsck -y repairs nothing yet: exit 8, the volume unchanged (rc $rc)"
"$D/fsck_vintagefs_hfs" -n "/dev/r$Z" >/dev/null; rc=$?
[ $rc = 8 ]; ok $? "fsck -n on a disk of zeros exits 8 (rc $rc)"
me=$(id -un)
out=$(VF_FS_TEST_ROOT=1 VF_FS_TEST_USER="$me" "$D/fsck_vintagefs_hfs" -n "/dev/r$C"); rc=$?
[ $rc = 0 ] && [ "$(printf '%s\n' "$out" | head -n 1)" = "drop to $me uid $(id -u) gid $(id -g)" ]
ok $? "fsck -n as root: becomes the role user before it reads past the MDB (rc $rc, '$out')"
VF_FS_TEST_ROOT=1 VF_FS_TEST_USER=_vintagefs_nobody_here "$D/fsck_vintagefs_hfs" -y "/dev/r$C" >/dev/null 2>&1; rc=$?
[ $rc = 8 ]; ok $? "fsck -y as root without the role user: checks nothing, exits 8 (rc $rc)"
out=$(VF_FS_TEST_ROOT=1 VF_FS_TEST_USER=_vintagefs_nobody_here "$D/fsck_vintagefs_hfs" -q "/dev/r$C"); rc=$?
[ $rc = 0 ] && [ -z "$out" ]; ok $? "fsck -q as root reads only the MDB, with no drop (rc $rc)"
"$D/fsck_vintagefs_hfs" -x "/dev/r$C" >/dev/null 2>&1; rc=$?
[ $rc = 8 ]; ok $? "fsck with an unknown option exits 8 (rc $rc)"

M="$D/mnt"; mkdir -p "$M"
out=$("$D/mount_vintagefs_hfs" -o nodev -o noowners -o nosuid "/dev/$C" "$M"); rc=$?
[ $rc = 0 ] && [ "$out" = "fuse device=/dev/fd/3 mnt=$M bsd=$C ro=0 allow_other=0 fd3=device" ]
ok $? "as the console user: the device on fd 3, read-write, for this user only (rc $rc, '$out')"
out=$("$D/mount_vintagefs_hfs" -o nodev,rdonly "/dev/$C" "$M"); rc=$?
[ $rc = 0 ] && [ "$out" = "fuse device=/dev/fd/3 mnt=$M bsd=$C ro=1 allow_other=0 fd3=device" ]
ok $? "-o rdonly, in a list, mounts read-only (rc $rc, '$out')"
out=$("$D/mount_vintagefs_hfs" -o ro "/dev/$C" "$M"); rc=$?
case $out in *" ro=1 "*) r=0 ;; *) r=1 ;; esac; [ $rc = 0 ]; ok $((r + $?)) "-o ro mounts read-only too"
out=$(VF_FS_TEST_ROOT=1 VF_FS_TEST_USER="$me" "$D/mount_vintagefs_hfs" -o nodev "/dev/$C" "$M"); rc=$?
want="fuse device=/dev/fd/3 mnt=$M bsd=$C ro=0 allow_other=1 fd3=device
drop to $me uid $(id -u) gid $(id -g)
drop=0"
[ $rc = 0 ] && [ "$out" = "$want" ]; ok $? "as root: mounted for every user, then serving as the role user (rc $rc, '$out')"
VF_FS_TEST_ROOT=1 VF_FS_TEST_USER=_vintagefs_nobody_here "$D/mount_vintagefs_hfs" "/dev/$C" "$M" >/dev/null 2>&1; rc=$?
[ $rc != 0 ]; ok $? "as root without the role user: refuses to mount (rc $rc)"
"$D/mount_vintagefs_hfs" "/dev/$C" >/dev/null 2>&1; rc=$?
[ $rc != 0 ]; ok $? "mount without a mount point: usage (rc $rc)"
echo "1..$n"
exit $bad
