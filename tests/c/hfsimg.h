/* platform: host-agnostic -- test images: a fresh classic HFS volume formatted by libhfs, and hfsck's verdict on one */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_HFSIMG_H
#define VF_HFSIMG_H
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "hfs/check.h"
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

/* hfsck's checks on PATH (src/hfs/check.c): 0 when they find nothing wrong, else how many problems (or -1 if it
 * cannot be read). Not hfsck's exit status, which is 0 whatever it finds short of a fatal error. Its report goes to
 * stdout only when VF_TEST_VERBOSE is set. */
static int hfsimg_check(const char *path) {
  int problems = 0, out = dup(1), quiet = !getenv("VF_TEST_VERBOSE");
  fflush(stdout);
  if (quiet) { int null = open("/dev/null", O_WRONLY); if (null >= 0) { dup2(null, 1); close(null); } }
  int r = vf_check(path, &problems);
  fflush(stdout);
  if (quiet && out >= 0) dup2(out, 1);
  if (out >= 0) close(out);
  return r < 0 ? -1 : problems;
}
#endif
