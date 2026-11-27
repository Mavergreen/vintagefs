/* platform: host-agnostic -- test images: a fresh classic HFS volume formatted by libhfs, and hfsck's verdict on one */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_HFSIMG_H
#define VF_HFSIMG_H
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include "hfs/hfsapi.h"

/* makes PATH (a new file under TMPDIR, named into path) of BYTES and formats it as volume NAME; 0 or -1 */
static int hfsimg_make(char *path, size_t pathsize, unsigned long bytes, const char *name) {
  const char *t = getenv("TMPDIR");
  snprintf(path, pathsize, "%s/vf-hfs.XXXXXX", t && *t ? t : "/tmp");
  int fd = mkstemp(path);
  if (fd < 0) return -1;
  int bad = ftruncate(fd, (off_t)bytes); close(fd);
  if (bad || hfs_format(path, 0, 0, name, 0, NULL) == -1) { fprintf(stderr, "hfsimg_make: %s\n", hfs_error); return -1; }
  return 0;
}

/* runs `$VF_HFSCK -n PATH`: 0 when hfsck finds nothing wrong, else its exit status (or -1 without VF_HFSCK) */
static int hfsimg_check(const char *path) {
  const char *ck = getenv("VF_HFSCK");
  if (!ck || !*ck) { fprintf(stderr, "hfsimg_check: VF_HFSCK is not set\n"); return -1; }
  pid_t p = fork();
  /* hfsck prints its progress on stdout and its findings on stderr */
  if (p == 0) { if (!freopen("/dev/null", "w", stdout)) _exit(127); execl(ck, ck, "-n", path, (char *)NULL); _exit(127); }
  int st = 0;
  if (p < 0 || waitpid(p, &st, 0) < 0) return -1;
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
#endif
