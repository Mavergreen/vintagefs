/* platform: host-agnostic -- check.h, on hfsck's checks (hfsck/ck_*.c and hfsck.c, without its main, and with util.c's ask() renamed:
 *           build/hfsutils.sh) */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>
/* platform: hfsck.h includes libhfs.h, which includes hfs.h, which has no include guard */
#define VF_HFSAPI_H
#include "../hfsck/hfsck.h"
#include "check.h"
#include "devopen.h"
#include "verify.h"

/* hfsck's option word: no HFSCK_REPAIR, so every check only reports */
int options;
static int found;

/* hfsck asks this about each problem it finds; the answer "no" leaves the volume as it is */
int ask(char *question, ...) {
  va_list ap;
  va_start(ap, question);
  vprintf(question, ap);
  va_end(ap);
  printf(".\n");
  found++;
  return 0;
}

static void say(void *ctx, const char *problem) { (void)ctx; printf("%s.\n", problem); }

int vf_check(const char *device, int *problems) {
  hfsvol vol;
  options = 0; found = 0;
  v_init(&vol, HFS_OPT_NOCACHE);
  if (v_open(&vol, device, HFS_MODE_RDONLY) == -1) return errno ? -errno : -EIO;
  /* platform: the bundle claims only unpartitioned volumes (the MDB at byte 1024), so partition 0, the whole medium */
  if (v_geometry(&vol, 0) == -1 || l_getmdb(&vol, &vol.mdb, 0) == -1) {
    int e = errno ? -errno : -EIO;
    v_close(&vol);
    return e;
  }
  int fatal = hfsck(&vol);
  vol.flags |= HFS_VOL_MOUNTED;
  v_close(&vol);
  *problems = found + (fatal ? 1 : 0);
  /* hfsck checks the MDB; its volume and B*-tree checks are stubs in 3.2.6, so the structure is checked here */
  if (fatal) return 0;
  int fd = vf_open_device(device, O_RDONLY);
  if (fd < 0) return -errno;
  int n = vf_verify(fd, say, NULL);
  close(fd);
  if (n < 0) return n;
  *problems += n;
  return 0;
}
