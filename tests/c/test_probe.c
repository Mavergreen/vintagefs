/* platform: host-agnostic -- the DiskArbitration bundle's decisions: which volumes it claims, the identity it gives
 *           them (-k), and what its checker finds */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "check.h"
#include "hfsimg.h"
#include "hfs/check.h"
#include "hfs/probe.h"

/* spec: VM run 2026-11-28 -- on 10.9, a process dropped to _vintagefs cannot open "/dev/fd/N" for a device it has no
 *       permission on, read-only or not; while DROPPED, open() refuses such paths as 10.9 does
 * platform: the checker (libhfs, hfsck) is linked into this program, so its open() binds to this one first */
static int dropped;
int open(const char *path, int flags, ...) {
  static int (*real)(const char *, int, ...);
  if (!real) real = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open");
  if (dropped && strncmp(path, "/dev/fd/", 8) == 0) { errno = EACCES; return -1; }
  int mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
  return real(path, flags, mode);
}

/* platform: classic HFS's MDB is at byte 1024; drCrDate at offset 2, drVN (a Pascal string) at 36, drEmbedSigWord at 124 */
#define MDB 1024

static void poke(const char *img, off_t at, const void *bytes, size_t n) {
  int fd = open(img, O_RDWR);
  CHECK(fd >= 0 && pwrite(fd, bytes, n, at) == (ssize_t)n);
  if (fd >= 0) close(fd);
}

/* vf_probe on IMG, writable or not, into name */
static int probe(const char *img, int writable, char *name, size_t n) {
  int fd = open(img, O_RDONLY);
  if (fd < 0) return -999;
  int r = vf_probe(fd, writable, name, n);
  close(fd);
  return r;
}

static int uuid(const char *img, char out[37]) {
  int fd = open(img, O_RDONLY);
  if (fd < 0) return -999;
  int r = vf_probe_uuid(fd, out);
  close(fd);
  return r;
}

/* a file of N bytes: zeros, then BYTES at AT */
static void blank(char *path, size_t pathsize, size_t n, off_t at, const void *bytes, size_t bn) {
  const char *t = getenv("TMPDIR");
  snprintf(path, pathsize, "%s/vf-probe.XXXXXX", t && *t ? t : "/tmp");
  int fd = mkstemp(path);
  CHECK(fd >= 0 && ftruncate(fd, (off_t)n) == 0);
  if (fd >= 0) close(fd);
  if (bytes) poke(path, at, bytes, bn);
}

static void claims(void) {
  char img[1024], name[256];
  if (hfsimg_make(img, sizeof img, 800 * 1024, "Classic")) { CHECK(0); return; }
  CHECK_EQ(probe(img, 1, name, sizeof name), 1); CHECK(strcmp(name, "Classic") == 0);
  CHECK_EQ(probe(img, 0, name, sizeof name), 0);  /* read-only media: 10.9's own HFS driver reads it */
  poke(img, MDB + 124, "H+", 2);                  /* an HFS wrapper around HFS+: 10.9's driver mounts the HFS+ inside */
  CHECK_EQ(probe(img, 1, name, sizeof name), 0);
  poke(img, MDB, "H+", 2);                        /* HFS+ itself */
  CHECK_EQ(probe(img, 1, name, sizeof name), 0);
  poke(img, MDB, "HX", 2);                        /* HFSX */
  CHECK_EQ(probe(img, 1, name, sizeof name), 0);
  unlink(img);
}

static void names(void) {
  char img[1024], name[256];
  if (hfsimg_make(img, sizeof img, 800 * 1024, "A/B \xa5")) { CHECK(0); return; }  /* MacRoman 0xA5 is a bullet */
  CHECK_EQ(probe(img, 1, name, sizeof name), 1);
  CHECK(strcmp(name, "A:B \xe2\x80\xa2") == 0);   /* '/' shows as ':', as 10.9's driver shows it */
  unlink(img);
}

static void declines(void) {
  char p[1024], name[256];
  unsigned char fat[512] = { 0xEB, 0x3C, 0x90 };
  memcpy(fat + 54, "FAT12   ", 8); fat[510] = 0x55; fat[511] = 0xAA;
  blank(p, sizeof p, 1474560, 0, fat, sizeof fat);
  CHECK_EQ(probe(p, 1, name, sizeof name), 0); unlink(p);
  blank(p, sizeof p, 512, 0, NULL, 0);
  CHECK_EQ(probe(p, 1, name, sizeof name), 0); unlink(p);
  blank(p, sizeof p, MDB + 6, MDB, "BD", 2);      /* the MDB cut short */
  CHECK_EQ(probe(p, 1, name, sizeof name), 0);
  char u[37];
  CHECK(uuid(p, u) < 0); unlink(p);
}

static void identity(void) {
  char img[1024], a[37], b[37], c[37];
  if (hfsimg_make(img, sizeof img, 800 * 1024, "Classic")) { CHECK(0); return; }
  CHECK_EQ(uuid(img, a), 0); CHECK_EQ(uuid(img, b), 0);
  CHECK(strcmp(a, b) == 0);
  CHECK_EQ(strlen(a), 36);
  CHECK(a[8] == '-' && a[13] == '-' && a[18] == '-' && a[23] == '-');
  CHECK(a[14] == '8');                            /* version 8: derived by a documented rule */
  CHECK(strchr("89AB", a[19]) != NULL);           /* the RFC 9562 variant */
  for (int i = 0; i < 36; i++) CHECK(a[i] == '-' || (a[i] >= '0' && a[i] <= '9') || (a[i] >= 'A' && a[i] <= 'F'));
  poke(img, MDB + 36, "\005Other", 6);            /* renamed */
  CHECK_EQ(uuid(img, c), 0); CHECK(strcmp(a, c) != 0);
  poke(img, MDB + 36, "\007Classic", 8);
  CHECK_EQ(uuid(img, c), 0); CHECK(strcmp(a, c) == 0);
  poke(img, MDB + 2, "\0\0\0\1", 4);              /* another creation date */
  CHECK_EQ(uuid(img, c), 0); CHECK(strcmp(a, c) != 0);
  unlink(img);
}

static void checker(void) {
  char img[1024]; int problems = -1;
  if (hfsimg_make(img, sizeof img, 800 * 1024, "Classic")) { CHECK(0); return; }
  CHECK_EQ(vf_check(img, &problems), 0); CHECK_EQ(problems, 0);
  poke(img, MDB + 2, "\0\0\0\0", 4);              /* "Volume creation date is unset" */
  problems = -1;
  CHECK_EQ(vf_check(img, &problems), 0); CHECK(problems >= 1);
  unsigned char m[2] = { 0, 0 };
  int fd = open(img, O_RDONLY); CHECK(fd >= 0 && pread(fd, m, 2, MDB + 2) == 2); if (fd >= 0) close(fd);
  CHECK(m[0] == 0 && m[1] == 0);                  /* reporting only: nothing repaired */
  unlink(img);
  CHECK(vf_check("/nonexistent/vf-image", &problems) < 0);
  /* a disk of zeros, by path and by descriptor (how the checker gets it): a problem, never a crash */
  char z[1024], fdp[32]; blank(z, sizeof z, 1024 * 1024, 0, NULL, 0);
  problems = 0; int r = vf_check(z, &problems); CHECK(r < 0 || problems >= 1);
  int zfd = open(z, O_RDONLY); snprintf(fdp, sizeof fdp, "/dev/fd/%d", zfd);
  problems = 0; r = vf_check(fdp, &problems); CHECK(r < 0 || problems >= 1);
  close(zfd); unlink(z);
  /* spec: VM run 2026-11-28 -- fsck as root drops to _vintagefs before it checks "/dev/fd/N", whose path macOS checks
   *       against the device's own permissions: the checker duplicates the descriptor */
  if (hfsimg_make(img, sizeof img, 800 * 1024, "Classic")) { CHECK(0); return; }
  int cfd = open(img, O_RDONLY); CHECK(cfd >= 0);
  snprintf(fdp, sizeof fdp, "/dev/fd/%d", cfd);
  dropped = 1;
  problems = -1; CHECK_EQ(vf_check(fdp, &problems), 0); CHECK_EQ(problems, 0);
  dropped = 0;
  close(cfd); unlink(img);
}

int main(void) {
  claims(); names(); declines(); identity(); checker();
  return CHECK_DONE();
}
