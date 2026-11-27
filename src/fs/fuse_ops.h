/* platform: macOS-only -- the mount tool's FUSE side: serves one classic HFS volume through Mavergreen macFUSE */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_FUSE_OPS_H
#define VF_FUSE_OPS_H

/* mounts DEVICE (a path; /dev/fd/N works) at MOUNTPOINT and serves it until it is unmounted; read-only when READONLY,
 * or when the volume was not unmounted cleanly. BSDNAME ("disk3s2") names the disk to DiskArbitration (via fsname).
 * Returns 0, or non-zero if it could not mount. */
int vf_fuse_main(const char *device, const char *mountpoint, int readonly, const char *bsdname);
#endif
