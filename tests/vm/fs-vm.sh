#!/bin/sh
# platform: macOS-only -- runs on Mac OS X 10.9, from tests/vm/fs.sh's staging folder: the mount tool by hand on a raw
#           classic HFS image, through the installed Mavergreen macFUSE
# usage: sh fs-vm.sh   (cwd holds vintagefs-fs and raw800k.hfs; scratch goes to ../out)
# spec: DETAILS.md -- SPDX-License-Identifier: GPL-2.0-or-later
set -u
# platform: /var/tmp is a symlink to /private/var/tmp, and mount(8) names the resolved path
W="$(cd .. && pwd -P)"; O="$W/out"; M="$W/m"; mkdir -p "$O" "$M"
fail=0
ok() { echo "ok: $*"; }
no() { echo "FAIL: $*"; fail=1; }
# platform: the shared 10.9 VM carries darkmode's MIP injector, which must be switched off for any other product's tests
[ -f /usr/share/mip/disabled ] || { echo "FAIL: /usr/share/mip/disabled is missing (MIP is on): not testing"; exit 1; }
[ -f /usr/local/lib/libfuse3.4.dylib ] || { echo "FAIL: Mavergreen macFUSE is not installed"; exit 1; }
echo "macFUSE: $(pkgutil --pkg-info dev.mavergreen.macfuse 2>/dev/null | awk '/^version/ {print $2}')"
# platform: classic HFS keeps drAtrb at MDB offset 10 (byte 1034); its bit 8, "unmounted cleanly", is the high byte's bit 0
# platform: while hdiutil has the image attached, the image file lags the device: read the device then
clean_bit() { dd if="$1" bs=512 skip=2 count=1 2>/dev/null | od -An -tu1 -j10 -N1 | awk 'NF { print $1 % 2; exit }'; }
fi_hex() { xattr -px com.apple.FinderInfo "$1" 2>/dev/null | tr -d ' \n'; }

img="$O/vol.hfs"; cp raw800k.hfs "$img"
# platform: hdiutil on 10.9 takes a raw volume file only when told it is one
d=$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$img" | awk '/^\/dev\/disk/ {print $1; exit}')
[ -n "$d" ] || { echo "FAIL: hdiutil attach"; exit 1; }
pid=
cleanup() { [ -n "$pid" ] && kill "$pid" 2>/dev/null; umount "$M" 2>/dev/null; hdiutil detach -quiet -force "$d" 2>/dev/null; }
trap cleanup EXIT
./vintagefs-fs "$d" "$M" > "$O/fs.log" 2>&1 & pid=$!
n=0; while [ $n -lt 30 ] && ! mount | grep -q " on $M "; do sleep 1; n=$((n + 1)); done
line=$(mount | grep " on $M ")
if [ -n "$line" ]; then ok "mounted: $line"; else echo "FAIL: not mounted in 30 s: $(cat "$O/fs.log")"; exit 1; fi
case "$line" in "vintagefs_hfs@${d#/dev/} on "*) ok "fsname names the disk" ;; *) no "fsname: $line" ;; esac
[ "$(clean_bit "$d")" = 0 ] && ok "clean bit cleared while mounted read-write" || no "clean bit still set while mounted"

grep -qx "classic hfs check" "$M/hello.txt" && ok "reads hello.txt" || no "hello.txt: $(cat "$M/hello.txt" 2>&1)"
dd if=/dev/urandom of="$O/blob" bs=1k count=200 2>/dev/null
cp "$O/blob" "$M/blob" && cmp -s "$O/blob" "$M/blob" && ok "cp in, cmp" || no "cp in"
mkdir "$M/dir" && mv "$M/blob" "$M/dir/moved" && cmp -s "$O/blob" "$M/dir/moved" && ok "mkdir, mv" || no "mkdir, mv"
rm "$M/dir/moved" && rmdir "$M/dir" && ! [ -e "$M/dir" ] && ok "rm, rmdir" || no "rm, rmdir"
touch "$M/doc"
want=5445585474747874010000400020000000000000000000000000000000000000
xattr -wx com.apple.FinderInfo "$want" "$M/doc" && [ "$(fi_hex "$M/doc")" = "$want" ] && ok "FinderInfo round trip" || no "FinderInfo: $(fi_hex "$M/doc")"

# platform: classic Mac OS keeps an application's code in its resource fork and its type in Finder info
printf 'data fork\n' > "$O/App"; dd if=/dev/urandom of="$O/App/..namedfork/rsrc" bs=1k count=50 2>/dev/null
xattr -wx com.apple.FinderInfo 4150504c4d4f5353000000000000000000000000000000000000000000000000 "$O/App"
ditto "$O/App" "$M/App" && ditto "$M/App" "$O/App2" || no "ditto"
cmp -s "$O/App" "$O/App2" && ok "data fork round trip" || no "data fork differs"
cmp -s "$O/App/..namedfork/rsrc" "$O/App2/..namedfork/rsrc" && ok "resource fork round trip (51200 bytes)" || no "resource fork differs: $(ls -l "$O/App2/..namedfork/rsrc")"
[ "$(fi_hex "$O/App2")" = "$(fi_hex "$O/App")" ] && ok "FinderInfo through ditto" || no "FinderInfo after ditto: $(fi_hex "$O/App2")"
dots=$(ls -aR "$M" | grep -c '^\._')
[ "$dots" = 0 ] && ok "no ._ files" || no "$dots ._ files: $(ls -aR "$M" | grep '^\._' | head -3)"

umount "$M" && ok "umount" || no "umount: $(umount "$M" 2>&1)"
n=0; while [ $n -lt 15 ] && kill -0 "$pid" 2>/dev/null; do sleep 1; n=$((n + 1)); done
kill -0 "$pid" 2>/dev/null && no "server still running 15 s after umount" || { wait "$pid"; ok "server exited ($?)"; }
pid=
[ "$(clean_bit "$d")" = 1 ] && ok "clean bit set on the device after umount" || no "clean bit clear on the device after umount"
hdiutil detach -quiet "$d" || hdiutil detach -quiet -force "$d"
[ "$(clean_bit "$img")" = 1 ] && ok "clean bit set after umount" || no "clean bit clear after umount"
cp vintagefs-fs fsck_vintagefs_hfs
out=$(./fsck_vintagefs_hfs -n "$img" 2>&1) && ok "fsck_vintagefs_hfs -n finds nothing wrong" || no "fsck -n: $out"
grep -i 'error\|warn' "$O/fs.log" && no "the server logged the above" || :
exit $fail
