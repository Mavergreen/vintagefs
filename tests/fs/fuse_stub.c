/* platform: macOS-only -- tests/fs-test.sh's stand-in for fuse_ops.c: prints what the mount role asked for, and runs
 *           its drop, without macFUSE (which never runs on a development Mac) */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <sys/stat.h>
#include "fs/fuse_ops.h"

int vf_fuse_main(const struct vf_mount *m) {
  struct stat st;
  int dev = fstat(3, &st) == 0 && (S_ISBLK(st.st_mode) || S_ISCHR(st.st_mode));
  printf("fuse device=%s mnt=%s bsd=%s ro=%d allow_other=%d fd3=%s\n", m->device, m->mountpoint, m->bsdname, m->readonly,
         m->allow_other, dev ? "device" : "none");
  if (m->drop) printf("drop=%d\n", m->drop());
  return 0;
}
