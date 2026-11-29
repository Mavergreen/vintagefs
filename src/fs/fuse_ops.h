/* platform: macOS-only -- the mount tool's FUSE side: serves one classic HFS volume through Mavergreen macFUSE */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_FUSE_OPS_H
#define VF_FUSE_OPS_H

struct vf_mount {
  const char *device;      /* a path; /dev/fd/N works */
  const char *mountpoint;
  const char *bsdname;     /* "disk3s2": names the disk to DiskArbitration (through fsname) */
  int readonly;            /* also read-only, whatever this says, when the volume was not unmounted cleanly */
  int allow_other;         /* a mount by root, for every user */
  int (*drop)(void);       /* when set, called once mounted and before the first request; non-zero stops serving */
  int ready_fd;            /* when >= 0: written once the volume is open and served, closed unwritten if it fails
                            * (ready.h) */
};

/* mounts M->device at M->mountpoint and serves it, in the foreground, until it is unmounted. 0, or non-zero if it
 * could not mount */
int vf_fuse_main(const struct vf_mount *m);
#endif
