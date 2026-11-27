#!/bin/sh
# platform: host-agnostic
#   usage: fs-bundle.sh --version V --program FILE --out DIR
#          Writes DIR/vintagefs_hfs.fs (replacing it): Contents/Info.plist, and FILE (build.sh fs's vintagefs-fs) in
#          Contents/Resources as vintagefs_hfs.util, fsck_vintagefs_hfs and mount_vintagefs_hfs, which picks its role
#          from the name it runs under (src/fs/main.c)
# spec: DETAILS.md -- SPDX-License-Identifier: GPL-2.0-or-later
set -eu
usage() { echo "usage: fs-bundle.sh --version V --program FILE --out DIR" >&2; exit 2; }
V=; prog=; out=
while [ $# -gt 0 ]; do
  case "$1" in
    --version) [ $# -ge 2 ] || usage; V=$2; shift 2 ;;
    --program) [ $# -ge 2 ] || usage; prog=$2; shift 2 ;;
    --out) [ $# -ge 2 ] || usage; out=$2; shift 2 ;;
    *) usage ;;
  esac
done
[ -n "$V" ] && [ -n "$prog" ] && [ -n "$out" ] || usage
[ -f "$prog" ] || { echo "fs-bundle.sh: no program at $prog" >&2; exit 1; }
# platform: DiskArbitration probes bundles in FSProbeOrder, lowest first; 10.9's hfs.fs probes at 1000 and claims
#           classic HFS itself (read-only), so this bundle goes first and leaves it the volumes it declines
ORDER=900
HFS_GUID=48465300-0000-11AA-AA11-00306543ECAC

# platform: DiskArbitration probes a bundle for each FSMediaTypes entry: Whole is a disk with no partition map (a floppy
#           image), the rest are content hints (media_type NAME writes one)
media_type() {
  printf '\t\t<key>%s</key>\n\t\t<dict>\n\t\t\t<key>FSMediaProperties</key>\n\t\t\t<dict>\n' "$1"
  if [ "$1" = Whole ]; then printf '\t\t\t\t<key>Leaf</key>\n\t\t\t\t<true/>\n\t\t\t\t<key>Whole</key>\n\t\t\t\t<true/>\n'
  else printf '\t\t\t\t<key>Content Hint</key>\n\t\t\t\t<string>%s</string>\n\t\t\t\t<key>Leaf</key>\n\t\t\t\t<true/>\n' "$1"; fi
  printf '\t\t\t</dict>\n\t\t\t<key>FSProbeArguments</key>\n\t\t\t<string>-p</string>\n\t\t\t<key>FSProbeExecutable</key>\n'
  printf '\t\t\t<string>vintagefs_hfs.util</string>\n\t\t\t<key>FSProbeOrder</key>\n\t\t\t<integer>%s</integer>\n\t\t</dict>\n' "$ORDER"
}
key() { printf '\t\t\t<key>%s</key>\n\t\t\t<%s>%s</%s>\n' "$1" "$2" "$3" "$2"; }

B="$out/vintagefs_hfs.fs"
rm -rf "$B"
mkdir -p "$B/Contents/Resources"
{
  printf '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n<plist version="1.0">\n<dict>\n'
  printf '\t<key>CFBundleIdentifier</key>\n\t<string>dev.mavergreen.vintagefs.hfs</string>\n'
  printf '\t<key>CFBundleName</key>\n\t<string>vintagefs_hfs</string>\n'
  printf '\t<key>CFBundlePackageType</key>\n\t<string>fs  </string>\n'
  printf '\t<key>CFBundleShortVersionString</key>\n\t<string>%s</string>\n\t<key>CFBundleVersion</key>\n\t<string>%s</string>\n' "$V" "$V"
  printf '\t<key>FSMediaTypes</key>\n\t<dict>\n'
  for t in $HFS_GUID Apple_HFS Whole; do media_type "$t"; done
  printf '\t</dict>\n\t<key>FSPersonalities</key>\n\t<dict>\n\t\t<key>HFS-vintagefs</key>\n\t\t<dict>\n'
  # platform: hfs.fs's own keys for a personality, less formatting (plan 2b) and XML output
  key FSMountArguments string ""
  key FSMountExecutable string mount_vintagefs_hfs
  key FSName string "Mac OS Standard (vintagefs)"
  key FSRepairArguments string -y
  key FSRepairExecutable string fsck_vintagefs_hfs
  key FSSubType integer 0
  key FSVerificationArguments string -fn
  key FSVerificationExecutable string fsck_vintagefs_hfs
  printf '\t\t\t<key>FSfileObjectsAreCasePreserving</key>\n\t\t\t<true/>\n\t\t\t<key>FSfileObjectsAreCaseSensitive</key>\n\t\t\t<false/>\n'
  printf '\t\t</dict>\n\t</dict>\n</dict>\n</plist>\n'
} > "$B/Contents/Info.plist"
chmod 644 "$B/Contents/Info.plist"
for n in vintagefs_hfs.util fsck_vintagefs_hfs mount_vintagefs_hfs; do
  cp "$prog" "$B/Contents/Resources/$n"
  chmod 755 "$B/Contents/Resources/$n"
done
