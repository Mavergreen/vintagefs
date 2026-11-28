/* platform: host-agnostic -- opening a volume's device by path, where the path may be "/dev/fd/N" */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_DEVOPEN_H
#define VF_DEVOPEN_H
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* spec: VM run 2026-11-28 -- a mount or fsck by root opens the device, drops to _vintagefs, then opens "/dev/fd/N",
 *       which macOS checks against the device's own permissions (EACCES): such a path is duplicated, never reopened.
 *       libhfs does the same (patches/hfsutils/0007). FLAGS' access mode must be one the descriptor allows. */
static inline int vf_open_device(const char *path, int flags) {
  if (strncmp(path, "/dev/fd/", 8) == 0 && path[8] >= '0' && path[8] <= '9') {
    char *end;
    long n = strtol(path + 8, &end, 10);
    int fl;
    if (*end != '\0' || n < 0 || n > 65535 || (fl = fcntl((int)n, F_GETFL)) == -1) { errno = EBADF; return -1; }
    if ((flags & O_ACCMODE) != O_RDONLY && (fl & O_ACCMODE) != O_RDWR) { errno = EACCES; return -1; }
    return dup((int)n);
  }
  return open(path, flags);
}
#endif
