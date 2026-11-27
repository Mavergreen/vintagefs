/* platform: macOS-only -- vintagefs-fs: mounts one classic HFS volume through macFUSE
 * usage: vintagefs-fs [-r] DEVICE MOUNTPOINT   (-r: read-only) */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <string.h>
#include "fuse_ops.h"

/* "/dev/rdisk3s2" or "/dev/disk3s2" as "disk3s2" */
static const char *bsd_name(const char *dev) {
  const char *b = strrchr(dev, '/');
  b = b ? b + 1 : dev;
  return strncmp(b, "rdisk", 5) == 0 ? b + 1 : b;
}

int main(int argc, char **argv) {
  int ro = 0, i = 1;
  if (i < argc && strcmp(argv[i], "-r") == 0) { ro = 1; i++; }
  if (argc - i != 2) { fprintf(stderr, "usage: vintagefs-fs [-r] DEVICE MOUNTPOINT\n"); return 2; }
  return vf_fuse_main(argv[i], argv[i + 1], ro, bsd_name(argv[i])) ? 1 : 0;
}
