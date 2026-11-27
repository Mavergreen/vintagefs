/* platform: host-agnostic -- libhfs as vintagefs patches it: write paths a filesystem server leans on, each image then
 *           checked by hfsutils' own hfsck (VF_HFSCK, built by build/hfsutils.sh tools) */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "check.h"
#include "hfsimg.h"

static void pattern(unsigned char *p, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) p[i] = (unsigned char)(i * 31 + i / 509 + seed); }

static void roundtrip(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  static unsigned char w[100000], r[100000]; pattern(w, sizeof w, 1);
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDWR); CHECK(v != NULL); if (!v) return;
  hfsfile *f = hfs_create(v, ":a", "TEXT", "ttxt"); CHECK(f != NULL);
  if (f) { CHECK_EQ(hfs_write(f, w, sizeof w), sizeof w); CHECK_EQ(hfs_close(f), 0); }
  CHECK_EQ(hfs_umount(v), 0);
  v = hfs_mount(img, 0, HFS_MODE_RDONLY); CHECK(v != NULL); if (!v) return;
  f = hfs_open(v, ":a"); CHECK(f != NULL);
  if (f) { CHECK_EQ(hfs_read(f, r, sizeof r), sizeof r); CHECK(memcmp(w, r, sizeof w) == 0); hfs_close(f); }
  hfs_umount(v);
  CHECK_EQ(hfsimg_check(img), 0); unlink(img);
}

/* the same file opened twice: each handle sees the other's writes, and both land whichever closes last
 * (seeking past the end is not libhfs's: hfsfs fills the gap itself) */
static void opened_twice(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  unsigned char a[3000], b[2000], r[5000]; pattern(a, sizeof a, 2); pattern(b, sizeof b, 3);
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDWR); CHECK(v != NULL); if (!v) return;
  hfsfile *f = hfs_create(v, ":a", "TEXT", "ttxt"); CHECK(f != NULL); if (f) hfs_close(f);
  hfsfile *h1 = hfs_open(v, ":a"), *h2 = hfs_open(v, ":a"); CHECK(h1 && h2);
  if (h1 && h2) {
    CHECK_EQ(hfs_write(h1, a, sizeof a), sizeof a);
    CHECK_EQ(hfs_seek(h2, 3000, HFS_SEEK_SET), 3000);
    CHECK_EQ(hfs_write(h2, b, sizeof b), sizeof b);
    CHECK_EQ(hfs_close(h1), 0); CHECK_EQ(hfs_close(h2), 0);
  }
  hfsfile *h3 = hfs_open(v, ":a"); CHECK(h3 != NULL);
  if (h3) {
    hfsdirent e; CHECK_EQ(hfs_fstat(h3, &e), 0); CHECK_EQ(e.u.file.dsize, 5000);
    CHECK_EQ(hfs_read(h3, r, sizeof r), sizeof r);
    CHECK(memcmp(r, a, sizeof a) == 0); CHECK(memcmp(r + 3000, b, sizeof b) == 0);
    hfs_close(h3);
  }
  CHECK_EQ(hfs_umount(v), 0);
  CHECK_EQ(hfsimg_check(img), 0); unlink(img);
}

/* a path lookup sees a write before the writer closes (FUSE's getattr works by path) */
static void stat_sees_unclosed_write(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  unsigned char a[5000]; pattern(a, sizeof a, 4);
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDWR); CHECK(v != NULL); if (!v) return;
  hfsfile *f = hfs_create(v, ":a", "TEXT", "ttxt"); CHECK(f != NULL);
  if (f) {
    CHECK_EQ(hfs_write(f, a, sizeof a), sizeof a);
    hfsdirent e; CHECK_EQ(hfs_stat(v, ":a", &e), 0); CHECK_EQ(e.u.file.dsize, 5000);
    CHECK_EQ(hfs_truncate(f, 1000), 0);
    CHECK_EQ(hfs_stat(v, ":a", &e), 0); CHECK_EQ(e.u.file.dsize, 1000);
    hfs_close(f);
  }
  CHECK_EQ(hfs_umount(v), 0);
  CHECK_EQ(hfsimg_check(img), 0); unlink(img);
}

/* renaming or moving an open file: the open handle follows it */
static void rename_while_open(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  unsigned char a[4000]; pattern(a, sizeof a, 5);
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDWR); CHECK(v != NULL); if (!v) return;
  CHECK_EQ(hfs_mkdir(v, ":d"), 0);
  hfsfile *f = hfs_create(v, ":a", "TEXT", "ttxt"); CHECK(f != NULL);
  if (f) {
    CHECK_EQ(hfs_rename(v, ":a", ":d:b"), 0);
    CHECK_EQ(hfs_write(f, a, sizeof a), sizeof a);
    CHECK_EQ(hfs_close(f), 0);
  }
  hfsdirent e; CHECK_EQ(hfs_stat(v, ":d:b", &e), 0); CHECK_EQ(e.u.file.dsize, 4000);
  CHECK_EQ(hfs_stat(v, ":a", &e), -1);
  CHECK_EQ(hfs_umount(v), 0);
  CHECK_EQ(hfsimg_check(img), 0); unlink(img);
}

/* Finder info set by path while the file is open survives the handle's close */
static void setattr_while_open(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  unsigned char a[600]; pattern(a, sizeof a, 7);
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDWR); CHECK(v != NULL); if (!v) return;
  hfsfile *f = hfs_create(v, ":a", "TEXT", "ttxt"); CHECK(f != NULL);
  if (f) {
    hfsdirent e; CHECK_EQ(hfs_stat(v, ":a", &e), 0);
    memcpy(e.u.file.type, "APPL", 5); memcpy(e.u.file.creator, "MOSS", 5);
    CHECK_EQ(hfs_setattr(v, ":a", &e), 0);
    CHECK_EQ(hfs_write(f, a, sizeof a), sizeof a);
    CHECK_EQ(hfs_close(f), 0);
    CHECK_EQ(hfs_stat(v, ":a", &e), 0);
    CHECK(memcmp(e.u.file.type, "APPL", 4) == 0); CHECK(memcmp(e.u.file.creator, "MOSS", 4) == 0);
    CHECK_EQ(e.u.file.dsize, 600);
  }
  CHECK_EQ(hfs_umount(v), 0);
  CHECK_EQ(hfsimg_check(img), 0); unlink(img);
}

/* deleting an open file would free blocks the handle still writes to */
static void delete_while_open(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDWR); CHECK(v != NULL); if (!v) return;
  hfsfile *f = hfs_create(v, ":a", "TEXT", "ttxt"); CHECK(f != NULL);
  if (f) {
    errno = 0; CHECK_EQ(hfs_delete(v, ":a"), -1); CHECK_EQ(errno, EBUSY);
    CHECK_EQ(hfs_close(f), 0);
    CHECK_EQ(hfs_delete(v, ":a"), 0);
  }
  CHECK_EQ(hfs_umount(v), 0);
  CHECK_EQ(hfsimg_check(img), 0); unlink(img);
}

/* a write that doesn't fit: the part that fit is reported and kept, then ENOSPC */
static void full_volume(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  static unsigned char w[1024 * 1024]; pattern(w, sizeof w, 6);
  unsigned long n = 0;
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDWR); CHECK(v != NULL); if (!v) return;
  hfsfile *f = hfs_create(v, ":big", "BINA", "hDmp"); CHECK(f != NULL);
  if (f) {
    n = hfs_write(f, w, sizeof w);
    CHECK(n > 0 && n < sizeof w);
    errno = 0; CHECK_EQ(hfs_write(f, w, 512), (unsigned long)-1); CHECK_EQ(errno, ENOSPC);
    CHECK_EQ(hfs_close(f), 0);
  }
  CHECK_EQ(hfs_umount(v), 0);
  CHECK_EQ(hfsimg_check(img), 0);
  v = hfs_mount(img, 0, HFS_MODE_RDONLY); CHECK(v != NULL);
  if (v) {
    hfsdirent e; CHECK_EQ(hfs_stat(v, ":big", &e), 0); CHECK_EQ(e.u.file.dsize, n);
    static unsigned char r[1024 * 1024];
    f = hfs_open(v, ":big");
    if (f) { CHECK_EQ(hfs_read(f, r, n), n); CHECK(memcmp(r, w, n) == 0); hfs_close(f); }
    hfs_umount(v);
  }
  unlink(img);
}

static void vstat_20mb(void) {
  char img[1024]; CHECK_EQ(hfsimg_make(img, sizeof img, 20 * 1024 * 1024, "Twenty"), 0);
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDONLY); CHECK(v != NULL); if (!v) return;
  hfsvolent ve; CHECK_EQ(hfs_vstat(v, &ve), 0);
  CHECK(ve.totbytes > 19UL * 1024 * 1024 && ve.totbytes <= 20UL * 1024 * 1024);
  CHECK(ve.freebytes > 19UL * 1024 * 1024 && ve.freebytes <= ve.totbytes);
  hfs_umount(v); unlink(img);
}

int main(void) {
  roundtrip(); opened_twice(); stat_sees_unclosed_write(); rename_while_open(); setattr_while_open(); delete_while_open(); full_volume();
  vstat_20mb();
  return CHECK_DONE();
}
