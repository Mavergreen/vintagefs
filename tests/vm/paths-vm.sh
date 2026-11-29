#!/bin/sh
# platform: macOS-only -- runs on Mac OS X 10.9, from tests/vm/paths.sh's staging folder: every way into the plug-in,
#           and classic HFS mounted read-write through the filesystem bundle
# usage: sh paths-vm.sh   (cwd holds vintagefs.pkg, DMGCodecs.plugin and the fixtures; scratch goes to ../out)
set -u
W="$(cd .. && pwd)"; P=/Library/Plug-ins/DiskImages; O="$W/out"; mkdir -p "$O"
fail=0
ok() { echo "ok: $*"; }
no() { echo "FAIL: $*"; fail=1; }
ours() { hdiutil info | awk -v w="$W" '/^image-path/ {p = index($0, w) > 0} p && /^\/dev\/disk[0-9]+[ \t]/ {print $1}'; }
detach_all() { for d in $(ours); do hdiutil detach -quiet -force "$d"; done; }
helper=/usr/local/bin/mavergreen
uninstall() { ! pkgutil --pkgs | grep -qx dev.mavergreen.vintagefs || sudo -n "$helper" uninstall vintagefs >/dev/null; }
cleanup() { detach_all; uninstall; sudo -n rm -rf "$P/DMGCodecs.plugin"; }
trap cleanup EXIT
install() { sudo -n mkdir -p "$P" && sudo -n cp -R "$1" "$P/" && sudo -n chown -R root:wheel "$P/$1" || exit 1; }
# platform: the shared 10.9 VM carries darkmode's MIP injector, which must be switched off for any other product's tests
[ -f /usr/share/mip/disabled ] || { echo "FAIL: /usr/share/mip/disabled is missing (MIP is on): not testing"; exit 1; }
echo "macFUSE: $(pkgutil --pkg-info dev.mavergreen.macfuse 2>/dev/null | awk '/^version/ {print $2}')"
crashes() { ls "$HOME/Library/Logs/DiagnosticReports" /Library/Logs/DiagnosticReports 2>/dev/null | grep -c -E '^(diskimages-helper|hdiutil|DiskImageMounter)'; }
norm() { sed -E -e 's#/dev/disk[0-9]+(s[0-9]+)?#/dev/diskN#g' -e "s#$W#W#g"; }
sum() { md5 -q "$1"; }
dev_of() { hdiutil attach -nomount "$@" 2>&1 | awk '/^\/dev\/disk/ {print $1; exit}'; }
poke() { printf 'VINTAGEFS-WRITE-TEST' | dd of="/dev/r${1#/dev/}" bs=512 seek=1500 conv=sync 2>/dev/null; }
finder_info() { xattr -wx com.apple.FinderInfo "$(printf '%s' "$2" | xxd -p)000000000000000000000000000000000000000000000000" "$1"; }
attach_msg() { hdiutil attach -nobrowse -readonly -nomount "$1" 2>&1 | tail -n 1 | norm; }

FSB=/System/Library/Filesystems/vintagefs_hfs.fs/Contents/Resources
raw() { hdiutil attach -nobrowse -imagekey diskimage-class=CRawDiskImage "$@" 2>&1; }
img() { hdiutil attach -nobrowse "$@" 2>&1; }
mnt() { printf '%s\n' "$1" | awk -F'\t' '/^\/dev\/disk/ && $NF ~ /\// { m = $NF; sub(/^ +/, "", m); print m; exit }'; }
dsk() { printf '%s\n' "$1" | awk '/^\/dev\/disk/ { print $1; exit }'; }
how() { mount | awk -v m="$1" 'index($0, " on " m " (") { print; exit }'; }
# platform: a vintagefs volume's source is its disk (/dev/diskN), as DiskArbitration ties mounts to disks; macfuse is its type
ours_rw() { case "$(how "$1")" in /dev/disk*"(macfuse,"*read-only*) return 1 ;; /dev/disk*"(macfuse,"*) return 0 ;; esac; return 1; }
ours_ro() { case "$(how "$1")" in /dev/disk*"(macfuse,"*read-only*) return 0 ;; esac; return 1; }
apples() { case "$(how "$1")" in *"(hfs,"*) return 0 ;; esac; return 1; }
# platform: classic HFS's drAtrb is at MDB byte 10 (the MDB at 1024; a DiskCopy 4.2 image adds its 84-byte header);
#           "unmounted cleanly", bit 8, is that byte's bit 0
cbit() { dd if="$1" bs=1 skip=$(($2 + 1034)) count=1 2>/dev/null | od -An -tu1 | awk 'NF { print $1 % 2; exit }'; }
fsck_n() {
  d=$(hdiutil attach -nomount "$@" 2>/dev/null | awk '/^\/dev\/disk/ { print $1; exit }')
  [ -n "$d" ] || return 1
  "$FSB/fsck_vintagefs_hfs" -n "/dev/r${d#/dev/}" >/dev/null; r=$?
  hdiutil detach -quiet "$d"; return $r
}
eject() { hdiutil detach -quiet "$1" || hdiutil detach -quiet -force "$1"; }

hfs_bundle() {
  [ -x "$FSB/mount_vintagefs_hfs" ] || { no "the pkg did not install the filesystem bundle"; return; }
  cp raw800k.hfs "$O/c-raw.hfs"; cp classic-800k.image "$O/c-dc42.image"
  for spec in "raw $O/c-raw.hfs 0" "img $O/c-dc42.image 84"; do
    set -- $spec; o=$($1 "$2"); m=$(mnt "$o"); d=$(dsk "$o"); n=$(basename "$2")
    if [ -n "$m" ] && ours_rw "$m"; then ok "$n mounts read-write through vintagefs: $(how "$m" | norm)"; else no "$n: $o / $(how "$m")"; continue; fi
    diskutil info "$d" | grep -q 'Mac OS Standard (vintagefs)' && ok "$n: diskutil names it Mac OS Standard (vintagefs)" ||
      no "$n: diskutil info: $(diskutil info "$d" | grep -i -E 'personality|type' | tr '\n' ' ')"
    grep -qx "classic hfs check" "$m/hello.txt" && echo "written by vintagefs" > "$m/new.txt" &&
      [ "$(cat "$m/new.txt")" = "written by vintagefs" ] && ok "$n: reads and writes" || no "$n: read or write failed"
    if [ "$1" = img ]; then
      # platform: classic Mac OS keeps an application's code in its resource fork and its type in Finder info
      printf 'data fork\n' > "$O/App"; dd if=/dev/urandom of="$O/App/..namedfork/rsrc" bs=1k count=50 2>/dev/null
      finder_info "$O/App" APPLMOSS
      rm -rf "$O/App2"; ditto "$O/App" "$m/App" && ditto "$m/App" "$O/App2" &&
        cmp -s "$O/App" "$O/App2" && cmp -s "$O/App/..namedfork/rsrc" "$O/App2/..namedfork/rsrc" &&
        [ "$(xattr -px com.apple.FinderInfo "$O/App2")" = "$(xattr -px com.apple.FinderInfo "$O/App")" ] &&
        ok "$n: ditto carries an application's forks and Finder info both ways" || no "$n: ditto round trip"
      dots=$(ls -aR "$m" | grep -c '^\._')
      [ "$dots" = 0 ] && ok "$n: no ._ files" || no "$n: $dots ._ files"
    fi
    eject "$d"
    [ "$(cbit "$2" "$3")" = 1 ] && ok "$n: ejected, the clean bit is set" || no "$n: the clean bit is clear after eject"
    if [ "$1" = raw ]; then fsck_n -imagekey diskimage-class=CRawDiskImage "$2"; else fsck_n "$2"; fi &&
      ok "$n: checks clean" || no "$n: fsck -n finds problems"
  done
  # spec: 2026-11-27-vintagefs-design.md -- with nobody logged in DiskArbitration mounts as root, and the server serves
  #       (and parses the volume) as _vintagefs
  cp raw800k.hfs "$O/root.hfs"; mkdir -p "$O/rootmnt"
  d=$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$O/root.hfs" | awk '/^\/dev\/disk/ { print $1; exit }')
  if sudo -n "$FSB/mount_vintagefs_hfs" "$d" "$O/rootmnt"; then
    su=$(ps -axo uid=,command= | awk -v d="$d" '/mount_vintagefs_hfs/ && index($0, d " ") { print $1; exit }')
    [ -n "$su" ] && [ "$su" = "$(id -u _vintagefs)" ] && ok "a mount by root serves as _vintagefs" || no "a mount by root serves as uid '$su'"
    grep -qx "classic hfs check" "$O/rootmnt/hello.txt" && echo user > "$O/rootmnt/byuser" &&
      [ "$(cat "$O/rootmnt/byuser")" = user ] && ok "a mount by root: the logged-in user reads and writes" ||
      no "a mount by root: the logged-in user cannot read or write"
    [ "$(stat -f %u "$O/rootmnt/hello.txt")" = "$(id -u)" ] && ok "a mount by root: files belong to whoever looks" ||
      no "a mount by root: hello.txt belongs to uid $(stat -f %u "$O/rootmnt/hello.txt")"
    sudo -n umount "$O/rootmnt"
  else no "root could not mount $d"; fi
  # spec: 2026-11-27-vintagefs-design.md -- root reads only the MDB before it mounts, so a volume whose catalog is broken mounts, then its
  #       server fails after the drop; the mount program must not leave that dead mount behind
  cp raw800k.hfs "$O/broken.hfs"; printf '\000\000' | dd of="$O/broken.hfs" bs=1 seek=$((1024 + 152)) conv=notrunc 2>/dev/null
  d=$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$O/broken.hfs" | awk '/^\/dev\/disk/ { print $1; exit }')
  mkdir -p "$O/brokenmnt"
  if sudo -n "$FSB/mount_vintagefs_hfs" "$d" "$O/brokenmnt"; then no "a volume with no catalog mounted by root"
  elif mount | grep -q "/brokenmnt ("; then no "a failed mount by root left a dead mount"
  else ok "a failed mount by root leaves no mount behind"; fi
  sudo -n umount -f "$O/brokenmnt" 2>/dev/null; eject "$d"
  eject "$d"
  [ "$(cbit "$O/root.hfs" 0)" = 1 ] && fsck_n -imagekey diskimage-class=CRawDiskImage "$O/root.hfs" &&
    ok "a mount by root ejects clean" || no "a mount by root left the volume dirty or unsound"
  o=$(img ROCo.img); m=$(mnt "$o")
  [ -n "$m" ] && apples "$m" && ok "ROCo mounts read-only through Apple's hfs.fs" || no "ROCo: $o / $(how "$m")"
  eject "$(dsk "$o")"
  cp raw800k.hfs "$O/two-a.hfs"; cp classic-800k.image "$O/two-b.image"
  oa=$(raw "$O/two-a.hfs"); ob=$(img "$O/two-b.image"); ma=$(mnt "$oa"); mb=$(mnt "$ob")
  if [ -n "$ma" ] && [ -n "$mb" ] && [ "$ma" != "$mb" ] && ours_rw "$ma" && ours_rw "$mb"; then
    echo A > "$ma/which"; echo B > "$mb/which"
    [ "$(cat "$ma/which")$(cat "$mb/which")" = AB ] && ok "two classic volumes at once, each written and read back" || no "two at once: wrong contents"
  else no "two at once: [$oa] [$ob]"; fi
  eject "$(dsk "$oa")"; eject "$(dsk "$ob")"
  fsck_n -imagekey diskimage-class=CRawDiskImage "$O/two-a.hfs" && fsck_n "$O/two-b.image" && ok "both check clean" || no "two at once: fsck -n finds problems"
  # spec: VM run 2026-11-28 -- any unmount makes DiskArbitration re-read which mount is which disk's, by the mount's
  #       source: a volume it lost track of says "unmounted" on eject, stays mounted, and its disk stays busy
  cp raw800k.hfs "$O/tie.hfs"; ot=$(raw "$O/tie.hfs"); dt=$(dsk "$ot"); mt=$(mnt "$ot")
  hdiutil create -quiet -size 2m -fs HFS+ -volname OTHER "$O/other.dmg"; oo=$(img "$O/other.dmg"); hdiutil detach -quiet "$(dsk "$oo")"
  if [ -n "$mt" ] && hdiutil detach -quiet "$dt" && [ -z "$(how "$mt")" ]; then ok "a classic volume still ejects after another disk is ejected"
  else no "eject after another disk's eject: [$mt] $(how "$mt")"; umount "$mt" 2>/dev/null; hdiutil detach -quiet -force "$dt"; fi
  cp raw800k.hfs "$O/dirty.hfs"; o=$(raw "$O/dirty.hfs"); m=$(mnt "$o"); d=$(dsk "$o")
  echo dirty > "$m/x" 2>/dev/null
  pid=$(ps -axo pid=,command= | awk -v d="$d" '/mount_vintagefs_hfs/ && index($0, d " ") { print $1; exit }')
  if [ -n "$pid" ]; then kill -9 "$pid"; sleep 1; umount -f "$m" 2>/dev/null || diskutil unmount force "$m" >/dev/null 2>&1; fi
  eject "$d"
  [ "$(cbit "$O/dirty.hfs" 0)" = 0 ] && ok "a killed server leaves the volume dirty" || no "the volume is clean after a kill (server pid '$pid')"
  o=$(raw "$O/dirty.hfs"); m=$(mnt "$o")
  [ -n "$m" ] && ours_ro "$m" && ok "a dirty volume mounts read-only next time" || no "dirty volume: $o / $(how "$m")"
  eject "$(dsk "$o")"
  # spec: 2026-11-27-vintagefs-hfs plan Review Focus 4 -- the disk yanked mid-write: dirty, so read-only next time;
  #       or, if the server finished first, clean and read-write
  cp raw800k.hfs "$O/yank.hfs"; o=$(raw "$O/yank.hfs"); m=$(mnt "$o"); d=$(dsk "$o")
  if [ -n "$m" ] && ours_rw "$m"; then
    dd if=/dev/urandom of="$m/big" bs=16k count=40 2>/dev/null & w=$!
    sleep 1; hdiutil detach -force "$d" >/dev/null 2>&1; wait $w 2>/dev/null
    o=$(raw "$O/yank.hfs"); m=$(mnt "$o")
    case "$(cbit "$O/yank.hfs" 0)" in
      0) [ -n "$m" ] && ours_ro "$m" && ok "yanked mid-write: dirty, mounted read-only next time" || no "yanked, dirty: $o / $(how "$m")" ;;
      1) [ -n "$m" ] && ours_rw "$m" && ok "yanked mid-write after the server finished: clean and read-write" || no "yanked, clean: $o / $(how "$m")" ;;
      *) no "yanked: cannot read the clean bit" ;;
    esac
    [ -n "$m" ] && grep -qx "classic hfs check" "$m/hello.txt" && ok "yanked mid-write: what was there still reads" || no "yanked: hello.txt unreadable"
    eject "$(dsk "$o")"
  else no "yank: $o / $(how "$m")"; fi
  o=$(img "$O/hfsplus.dmg"); m=$(mnt "$o")
  [ -n "$m" ] && apples "$m" && ok "HFS+ still mounts through Apple's hfs.fs" || no "HFS+: $o / $(how "$m")"
  eject "$(dsk "$o")"
  hdiutil create -quiet -size 8m -layout NONE "$O/wrap.dmg"
  d=$(dev_of "$O/wrap.dmg")
  if newfs_hfs -w -v WRAP "/dev/r${d#/dev/}" >/dev/null 2>&1 &&
     [ "$(dd if="/dev/r${d#/dev/}" bs=512 skip=2 count=1 2>/dev/null | od -An -c -N2 | tr -d ' \n')" = BD ]; then
    eject "$d"; o=$(img "$O/wrap.dmg"); m=$(mnt "$o")
    [ -n "$m" ] && apples "$m" && ok "HFS-wrapped HFS+ still mounts through Apple's hfs.fs" || no "wrapped HFS+: $o / $(how "$m")"
    eject "$(dsk "$o")"
  else eject "$d"; echo "skip: newfs_hfs -w made no HFS wrapper here"; fi
  cp raw800k.hfs "$O/locked.hfs"; chflags uchg "$O/locked.hfs"
  o=$(raw "$O/locked.hfs"); m=$(mnt "$o")
  [ -n "$m" ] && apples "$m" && ok "a locked classic image mounts read-only through Apple's hfs.fs" || no "locked: $o / $(how "$m")"
  eject "$(dsk "$o")"; chflags nouchg "$O/locked.hfs"
}

after_uninstall() {
  uninstall
  [ ! -e /System/Library/Filesystems/vintagefs_hfs.fs/Contents/Info.plist ] && ok "uninstall removes the bundle" || no "uninstall left the bundle"
  # platform: 10.9.5's DiskArbitration re-reads its bundles while it runs (and ignores SIGTERM): no restart (VM run 2026-11-28)
  o=$(raw "$O/c-raw.hfs"); m=$(mnt "$o")
  [ -n "$m" ] && apples "$m" && ok "after uninstall, classic HFS mounts read-only through Apple's hfs.fs again" || no "after uninstall: $o / $(how "$m")"
  eject "$(dsk "$o")"
}

for f in RdWr Rdxx ROCo Rken; do
  cp $f.data $f.img; cat $f.rsrc > $f.img/..namedfork/rsrc
  case $f in RdWr) finder_info $f.img dimgddsk ;; *) finder_info $f.img rohdddsk ;; esac
done
cp RdWr.data datafork-only.img
hdiutil create -quiet -size 1m -fs HFS+ -volname "VF HFSP" -layout NONE "$O/hfsplus.dmg"
hdiutil convert -quiet "$O/hfsplus.dmg" -format UDZO -o "$O/udzo.dmg"
declined="datafork-only.img Rken.img raw800k.hfs $O/hfsplus.dmg $O/udzo.dmg"

uninstall; sudo -n rm -rf "$P/VintageImages.plugin" "$P/DMGCodecs.plugin" || exit 1
for i in $declined; do eval "without_$(basename "$i" | tr -c 'a-zA-Z0-9\n' _)=\"\$(attach_msg \"\$i\")\""; detach_all; done
out=$(sudo -n installer -pkg "$PWD/vintagefs.pkg" -target / 2>&1) || { echo "FAIL: installing vintagefs.pkg: $out"; exit 1; }
# platform: the postinstall restarts diskarbitrationd, which takes a moment to come back
sleep 5
base_crashes=$(crashes)

for i in classic-800k.image classic-800k-tags.image; do
  out=$(hdiutil attach -nobrowse -readonly -mountpoint "$W/m" "$i" 2>&1)
  if [ $? -eq 0 ] && grep -qx "classic hfs check" "$W/m/hello.txt"; then ok "$i mounts through 10.9's hfs.fs and reads"; else no "$i: $out"; fi
  detach_all
done
out=$(hdiutil imageinfo classic-800k.image 2>&1)
if echo "$out" | grep -qx "Format: DC42" && echo "$out" | grep -qx "Format Description: Disk Copy 4.2"; then ok "imageinfo: DC42, Disk Copy 4.2"
else no "imageinfo DC42: $(echo "$out" | head -n 3 | tr '\n' ' ')"; fi
out=$(hdiutil verify classic-800k.image 2>&1) && ok "verify classic-800k.image" || no "verify classic-800k.image: $out"
out=$(hdiutil verify badsum-800k.image 2>&1) && no "verify badsum-800k.image passed: $out" || ok "verify badsum-800k.image fails: $(echo "$out" | tail -n 1)"

if [ "$(stat -f %Su /dev/console)" = "$(id -un)" ]; then
  # platform: 10.9's DiskImageMounter claims Disk Copy's type codes, not the .image extension; when it fails it leaves an
  #           alert on the console until someone dismisses it, so a failed open quits it
  cp classic-800k.image "$O/double-click.image"; finder_info "$O/double-click.image" dImgdCpy; open "$O/double-click.image"; n=0
  while [ $n -lt 30 ] && ! [ -f /Volumes/CLASSIC/hello.txt ]; do sleep 1; n=$((n + 1)); done
  if grep -qx "classic hfs check" /Volumes/CLASSIC/hello.txt 2>/dev/null; then ok "open (double-click) mounts it at /Volumes/CLASSIC"; else no "open did not mount it in 30 s"; killall DiskImageMounter 2>/dev/null; fi
  detach_all
else echo "skip: double-click needs the VM's console user logged in"; fi

for i in classic-800k.image classic-800k-tags.image; do
  cp "$i" "$O/w.image"; before=$(sum "$O/w.image"); tags=$(tail -c +$((84 + 819200 + 1)) "$O/w.image" | md5 -q)
  d=$(dev_of "$O/w.image")
  if [ -z "$d" ]; then no "$i: read-write attach failed"; continue; fi
  poke "$d" && wrote=1 || wrote=0
  hdiutil detach -quiet "$d"
  if [ $wrote = 1 ] && [ "$(sum "$O/w.image")" != "$before" ] && dd if="$O/w.image" bs=1 skip=$((84 + 1500 * 512)) count=20 2>/dev/null | grep -q VINTAGEFS-WRITE-TEST
  then ok "$i: a raw write lands in the image"; else no "$i: the raw write did not land (wrote=$wrote)"; fi
  out=$(hdiutil verify "$O/w.image" 2>&1) && ok "$i: verify passes after the write" || no "$i: verify after write: $out"
  [ "$(tail -c +$((84 + 819200 + 1)) "$O/w.image" | md5 -q)" = "$tags" ] && ok "$i: tag bytes untouched" || no "$i: tag bytes changed"
done

cp badsum-800k.image "$O/b.image"; cp classic-800k.image "$O/l.image"; chflags uchg "$O/l.image"
# platform: 10.9 verifies a format's checksum before attaching, as it does a UDIF's, so a damaged image needs -noverify
out=$(hdiutil attach -nomount "$O/b.image" 2>&1) && { no "badsum attached without -noverify: $out"; detach_all; } || ok "badsum refused at attach: $(echo "$out" | tail -n 1)"
for i in "$O/b.image" "$O/l.image"; do
  before=$(sum "$i"); d=$(dev_of -noverify "$i")
  if [ -z "$d" ]; then no "$(basename "$i"): did not attach"; continue; fi
  poke "$d" && no "$(basename "$i"): a write was accepted" || ok "$(basename "$i") attaches read-only"
  hdiutil detach -quiet "$d"; [ "$(sum "$i")" = "$before" ] || no "$(basename "$i") changed"
done
chflags nouchg "$O/l.image"

for f in "RdWr NDIF read/write" "Rdxx NDIF read-only" "ROCo NDIF compressed"; do
  set -- $f; n=$1; shift
  out=$(hdiutil attach -nobrowse -readonly -mountpoint "$W/m" $n.img 2>&1)
  if [ $? -eq 0 ] && grep -q "vintagefs fixture line 11999" "$W/m/text.txt"; then ok "$n mounts and reads"; else no "$n: $out"; fi
  detach_all
  out=$(hdiutil imageinfo $n.img 2>&1)
  if echo "$out" | grep -qx "Format: $n" && echo "$out" | grep -qx "Format Description: $*"; then ok "imageinfo: $n, $*"
  else no "imageinfo $n: $(echo "$out" | head -n 3 | tr '\n' ' ')"; fi
  before=$(sum $n.img); d=$(dev_of $n.img)
  if [ -n "$d" ]; then poke "$d" && no "$n accepted a write" || ok "$n attaches read-only"; hdiutil detach -quiet "$d"; fi
  [ "$(sum $n.img)" = "$before" ] || no "$n changed"
done

for i in $declined; do
  v=without_$(basename "$i" | tr -c 'a-zA-Z0-9\n' _); eval "w=\$$v"; got=$(attach_msg "$i"); detach_all
  [ "$got" = "$w" ] && ok "$(basename "$i") as without the plug-in: $got" || no "$(basename "$i"): without [$w] with [$got]"
done

for i in ROCo.img classic-800k.image; do
  cp -p "$i" "$O/s-$i"; [ $i = ROCo.img ] && cat ROCo.rsrc > "$O/s-$i/..namedfork/rsrc" && finder_info "$O/s-$i" rohdddsk
  before=$(sum "$O/s-$i"); d=$(dev_of -shadow "$O/s-$i.shadow" "$O/s-$i")
  if [ -z "$d" ]; then no "$i: -shadow attach failed"; continue; fi
  poke "$d" && wrote=1 || wrote=0
  hdiutil detach -quiet "$d"
  if [ $wrote = 1 ] && [ "$(sum "$O/s-$i")" = "$before" ] && [ -s "$O/s-$i.shadow" ]; then ok "$i: -shadow takes writes and leaves the image alone"
  else no "$i: -shadow (wrote=$wrote)"; fi
done

hfs_bundle
install DMGCodecs.plugin
a=$(hdiutil attach -nobrowse -readonly -mountpoint "$W/mu" ulfo.dmg 2>&1); b=$(hdiutil attach -nobrowse -readonly -mountpoint "$W/mc" classic-800k.image 2>&1)
if [ -f "$W/mu/ulfo.txt" ] && grep -qx "classic hfs check" "$W/mc/hello.txt" 2>/dev/null; then ok "with dmg-codecs installed too, a ULFO and a DC42 attach at once"
else no "with dmg-codecs: [$a] [$b]"; fi
detach_all

[ "$(crashes)" = "$base_crashes" ] || no "hdiutil, the helper or DiskImageMounter crashed"
after_uninstall
exit $fail
