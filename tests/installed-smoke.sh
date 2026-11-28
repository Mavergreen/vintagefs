#!/bin/sh
# platform: macOS-only -- runs ON Mac OS X 10.9 (release.yml's vm-test guest, or the maintainer's VM): installer, hdiutil, sudo
#   usage: installed-smoke.sh <PKG> <VERSION> [MACFUSE_PKG]
#          installs MACFUSE_PKG when given (Mavergreen macFUSE, which PKG requires), then PKG, proves it is VERSION,
#          attaches a DiskCopy 4.2 and a ROCo image through it, mounts a copy of the DiskCopy 4.2 image read-write
#          through the classic HFS bundle, writes, ejects and checks it, uninstalls with the mavergreen helper, and
#          proves 10.9 then refuses the DiskCopy 4.2 image again. With no arguments, exits 77.
# spec: shipyard check 29 -- a pkg-shipping repo installs its run's own pkg on 10.9 and runs it before publish
set -eu
[ "$#" -ge 2 ] || { echo "installed-smoke: needs <PKG> <VERSION>; only the 10.9 acceptance run passes them; skipping"; exit 77; }
pkg=$1 ver=$2 mfpkg=${3:-}
FSB=/System/Library/Filesystems/vintagefs_hfs.fs/Contents/Resources
F="$(cd "$(dirname "$0")" && pwd)/fixtures"
P=/Library/Plug-ins/DiskImages/VintageImages.plugin
# platform: the family's base component installs the mavergreen helper at /usr/local/bin, outside the prefix
helper=/usr/local/bin/mavergreen
fail() { echo "FAIL: $*"; exit 1; }
case "$(sw_vers -productVersion)" in 10.9|10.9.*) ;; *) fail "this is not Mac OS X 10.9" ;; esac
[ -f "$pkg" ] || fail "no $pkg"
if pkgutil --pkgs | grep -qx dev.mavergreen.vintagefs; then fail "this Mac already has a vintagefs receipt"; fi
W="$(mktemp -d /var/tmp/vf-smoke.XXXXXX)"
trap 'for m in "$W"/m-*; do [ -d "$m" ] && hdiutil detach -force "$m" >/dev/null 2>&1; done; rm -rf "$W"' EXIT
# platform: NDIF's block map lives in the resource fork, which a git checkout cannot carry; Rdxx and ROCo files are
#           Finder type rohd, creator ddsk
cp "$F/ndif/ROCo.data" "$W/roco.img"; cat "$F/ndif/ROCo.rsrc" > "$W/roco.img/..namedfork/rsrc"
xattr -wx com.apple.FinderInfo "$(printf rohdddsk | xxd -p)000000000000000000000000000000000000000000000000" "$W/roco.img"

if [ -n "$mfpkg" ]; then sudo installer -pkg "$mfpkg" -target / || fail "cannot install $mfpkg"; fi
sudo installer -pkg "$pkg" -target /
got="$(pkgutil --pkg-info dev.mavergreen.vintagefs | awk '$1 == "version:" { print $2 }')"
[ "$got" = "$ver" ] || fail "the installed dev.mavergreen.vintagefs is '$got', want $ver"
[ -d "$P" ] || fail "the pkg did not install $P"
"$helper" list | grep -q '^vintagefs ' || fail "mavergreen list does not show vintagefs"

hdiutil verify "$F/dc42/classic-800k.image" >/dev/null 2>&1 || fail "hdiutil verify classic-800k.image"
out="$(hdiutil attach -nobrowse -readonly -mountpoint "$W/m-dc42" "$F/dc42/classic-800k.image" 2>&1)" || fail "classic-800k.image does not attach: $out"
grep -qx "classic hfs check" "$W/m-dc42/hello.txt" || fail "classic-800k.image's hello.txt does not read back"
hdiutil detach "$W/m-dc42" >/dev/null || fail "classic-800k.image does not detach"
echo "ok: a DiskCopy 4.2 image verifies, attaches and reads"
out="$(hdiutil attach -nobrowse -readonly -mountpoint "$W/m-roco" "$W/roco.img" 2>&1)" || fail "the ROCo image does not attach: $out"
grep -q "vintagefs fixture line 11999" "$W/m-roco/text.txt" || fail "the ROCo image's text.txt does not read back"
hdiutil detach "$W/m-roco" >/dev/null || fail "the ROCo image does not detach"
echo "ok: a ROCo image attaches and reads"
[ -x "$FSB/mount_vintagefs_hfs" ] || fail "the pkg did not install the classic HFS bundle"
# platform: the postinstall restarts diskarbitrationd, which takes a moment to come back
sleep 5
cp "$F/dc42/classic-800k.image" "$W/rw.image"
out="$(hdiutil attach -nobrowse "$W/rw.image" 2>&1)" || fail "rw.image does not attach: $out"
d="$(printf '%s\n' "$out" | awk '/^\/dev\/disk/ { print $1; exit }')"
m="$(printf '%s\n' "$out" | awk -F'\t' '/^\/dev\/disk/ && $NF ~ /\// { m = $NF; sub(/^ +/, "", m); print m; exit }')"
line="$(mount | awk -v m="$m" 'index($0, " on " m " (") { print; exit }')"
case "$line" in /dev/disk*"(macfuse,"*read-only*|"") fail "rw.image is not mounted read-write by vintagefs: $line" ;; /dev/disk*"(macfuse,"*) ;; *) fail "rw.image is not vintagefs's: $line" ;; esac
echo "written on 10.9" > "$m/smoke.txt" || fail "cannot write to $m"
[ "$(cat "$m/smoke.txt")" = "written on 10.9" ] || fail "smoke.txt does not read back"
hdiutil detach "$d" >/dev/null || fail "rw.image does not eject"
# platform: drAtrb's "unmounted cleanly" bit is bit 0 of byte 1034 of the volume, after DiskCopy 4.2's 84-byte header
[ "$(($(dd if="$W/rw.image" bs=1 skip=$((84 + 1034)) count=1 2>/dev/null | od -An -tu1 | tr -d ' \n') % 2))" = 1 ] ||
  fail "rw.image is not marked clean after eject"
d="$(hdiutil attach -nomount "$W/rw.image" | awk '/^\/dev\/disk/ { print $1; exit }')"
if out="$("$FSB/fsck_vintagefs_hfs" -n "/dev/r${d#/dev/}" 2>&1)"; then rc=0; else rc=$?; fi; hdiutil detach -quiet "$d"
[ "$rc" = 0 ] || fail "rw.image does not check clean: $out"
echo "ok: a DiskCopy 4.2 image mounts read-write through the classic HFS bundle, takes a write, ejects clean"

sudo "$helper" uninstall vintagefs
[ ! -e "$P" ] || fail "uninstall left $P"
if pkgutil --pkgs | grep -qx dev.mavergreen.vintagefs; then fail "uninstall left the receipt"; fi
if hdiutil attach -nobrowse -readonly -mountpoint "$W/m-after" "$F/dc42/classic-800k.image" >/dev/null 2>&1; then
  fail "classic-800k.image still attaches after uninstall"
fi
echo "PASS: installed smoke ($ver)"
