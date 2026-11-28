/* platform: host-agnostic -- hfsfs: a classic HFS volume served by path, as FUSE asks, with forks, Finder info and the
 *           "unmounted cleanly" bit; every image is then checked by hfsutils' hfsck */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include "check.h"
#include "hfsimg.h"
#include "hfs/hfsfs.h"

#ifndef ENOATTR
#define ENOATTR ENODATA
#endif

static void pattern(unsigned char *p, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) p[i] = (unsigned char)(i * 13 + i / 511 + seed); }

/* drAtrb bit 8, read straight from the image */
static int clean_bit(const char *img) {
  unsigned char m[512]; int fd = open(img, O_RDONLY);
  if (fd < 0 || pread(fd, m, sizeof m, 1024) != (ssize_t)sizeof m) { if (fd >= 0) close(fd); return -1; }
  close(fd);
  return (m[10] << 8 | m[11]) >> 8 & 1;
}

/* every write libhfs makes while TRACING: where it landed, and whether it carried an MDB with the clean bit set */
static int tracing, nwrites;
static struct { off_t at; int clean_mdb; } writes[4096];
/* platform: libhfs is linked into this program, so its write() binds to this one first */
ssize_t write(int fd, const void *buf, size_t n) {
  static ssize_t (*real)(int, const void *, size_t);
  if (!real) real = (ssize_t (*)(int, const void *, size_t))dlsym(RTLD_NEXT, "write");
  if (tracing && nwrites < 4096) {
    off_t at = lseek(fd, 0, SEEK_CUR);
    const unsigned char *b = buf;
    writes[nwrites].at = at;
    writes[nwrites].clean_mdb = at <= 1024 && at + (off_t)n >= 1024 + 12 && (b[1024 - at + 10] & 1);
    nwrites++;
  }
  return real(fd, buf, n);
}

static hfsfs *fresh(char *img, size_t n, unsigned long bytes) {
  hfsfs *fs = NULL;
  CHECK_EQ(hfsimg_make(img, n, bytes, "Classic"), 0);
  CHECK_EQ(hfsfs_open(img, 0, &fs), 0);
  return fs;
}

static void done(hfsfs *fs, char *img) {
  if (fs) hfsfs_close(fs);
  CHECK_EQ(clean_bit(img), 1);
  CHECK_EQ(hfsimg_check(img), 0);
  unlink(img);
}

static void files_and_folders(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  unsigned char w[20000], r[20000]; pattern(w, sizeof w, 1);
  uint64_t fh = 0; struct stat st;
  CHECK_EQ(hfsfs_mkdir(fs, "/Folder"), 0);
  CHECK_EQ(hfsfs_create(fs, "/Folder/Doc", &fh), 0);
  CHECK_EQ(hfsfs_write(fs, fh, w, sizeof w, 0), (ssize_t)sizeof w);
  CHECK_EQ(hfsfs_getattr(fs, "/Folder/Doc", &st), 0);
  CHECK(S_ISREG(st.st_mode)); CHECK_EQ(st.st_size, (off_t)sizeof w);
  CHECK_EQ(hfsfs_read(fs, fh, r, sizeof r, 0), (ssize_t)sizeof r); CHECK(memcmp(w, r, sizeof w) == 0);
  CHECK_EQ(hfsfs_read(fs, fh, r, 100, 30000), 0);
  CHECK_EQ(hfsfs_release(fs, fh), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/Folder", &st), 0); CHECK(S_ISDIR(st.st_mode));
  CHECK_EQ(hfsfs_getattr(fs, "/", &st), 0); CHECK(S_ISDIR(st.st_mode));
  CHECK_EQ(hfsfs_getattr(fs, "/nothing", &st), -ENOENT);
  CHECK_EQ(hfsfs_mkdir(fs, "/Other"), 0);
  CHECK_EQ(hfsfs_rename(fs, "/Folder/Doc", "/Other/Moved"), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/Other/Moved", &st), 0); CHECK_EQ(st.st_size, (off_t)sizeof w);
  CHECK_EQ(hfsfs_getattr(fs, "/Folder/Doc", &st), -ENOENT);
  CHECK_EQ(hfsfs_rmdir(fs, "/Other"), -ENOTEMPTY);
  CHECK_EQ(hfsfs_unlink(fs, "/Other/Moved"), 0);
  CHECK_EQ(hfsfs_rmdir(fs, "/Other"), 0);
  CHECK_EQ(hfsfs_rmdir(fs, "/Folder"), 0);
  done(fs, img);
}

struct listing { int n; char names[8][64]; };
static int fill(void *ctx, const char *name, const struct stat *st) {
  struct listing *l = ctx; (void)st;
  if (l->n < 8) { strncpy(l->names[l->n], name, 63); l->names[l->n][63] = 0; }
  l->n++; return 0;
}

static void names_and_listing(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  uint64_t fh; struct stat st;
  CHECK_EQ(hfsfs_create(fs, "/a:b", &fh), 0); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_create(fs, "/Caf\xc3\xa9", &fh), 0); hfsfs_release(fs, fh);  /* NFC in */
  CHECK_EQ(hfsfs_create(fs, "/\xe4\xb8\x80", &fh), -EINVAL);
  CHECK_EQ(hfsfs_create(fs, "/12345678901234567890123456789012", &fh), -ENAMETOOLONG);
  struct listing l = { 0 };
  CHECK_EQ(hfsfs_readdir(fs, "/", fill, &l), 0);
  CHECK_EQ(l.n, 2);
  int saw_ab = 0, saw_cafe = 0;
  for (int i = 0; i < l.n && i < 8; i++) {
    if (strcmp(l.names[i], "a:b") == 0) saw_ab = 1;
    if (strcmp(l.names[i], "Cafe\xcc\x81") == 0) saw_cafe = 1;  /* NFD out */
  }
  CHECK(saw_ab); CHECK(saw_cafe);
  CHECK_EQ(hfsfs_getattr(fs, "/Cafe\xcc\x81", &st), 0);
  done(fs, img);
  /* on disk, the name is "a/b": the colon is classic Mac OS's separator */
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDONLY);
  if (v) { hfsdirent e; CHECK_EQ(hfs_stat(v, ":a/b", &e), 0); hfs_umount(v); }
}

static void renames(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  uint64_t fh; struct stat st; unsigned char w[700]; pattern(w, sizeof w, 2);
  CHECK_EQ(hfsfs_create(fs, "/a", &fh), 0); hfsfs_write(fs, fh, w, sizeof w, 0); hfsfs_release(fs, fh);
  /* a case-only rename keeps the file: HFS names compare without case */
  CHECK_EQ(hfsfs_rename(fs, "/a", "/A"), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/A", &st), 0); CHECK_EQ(st.st_size, 700);
  struct listing l = { 0 }; hfsfs_readdir(fs, "/", fill, &l); CHECK_EQ(l.n, 1); CHECK(strcmp(l.names[0], "A") == 0);
  /* POSIX rename replaces an existing file */
  CHECK_EQ(hfsfs_create(fs, "/b", &fh), 0); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_rename(fs, "/A", "/b"), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/b", &st), 0); CHECK_EQ(st.st_size, 700);
  CHECK_EQ(hfsfs_getattr(fs, "/A", &st), -ENOENT);
  /* ... and an empty folder by a folder, but never a folder by a file or a full folder */
  CHECK_EQ(hfsfs_mkdir(fs, "/d1"), 0); CHECK_EQ(hfsfs_mkdir(fs, "/d2"), 0);
  CHECK_EQ(hfsfs_rename(fs, "/b", "/d1"), -EISDIR);
  CHECK_EQ(hfsfs_rename(fs, "/d1", "/b"), -ENOTDIR);
  CHECK_EQ(hfsfs_rename(fs, "/d1", "/d2"), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/d1", &st), -ENOENT);
  CHECK_EQ(hfsfs_create(fs, "/d2/x", &fh), 0); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_mkdir(fs, "/d3"), 0);
  CHECK_EQ(hfsfs_rename(fs, "/d3", "/d2"), -ENOTEMPTY);
  done(fs, img);
}

static void writes_past_the_end_and_truncate(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  uint64_t fh; struct stat st; unsigned char w[100], r[3100]; pattern(w, sizeof w, 3);
  CHECK_EQ(hfsfs_create(fs, "/sparse", &fh), 0);
  CHECK_EQ(hfsfs_write(fs, fh, w, sizeof w, 3000), 100);
  CHECK_EQ(hfsfs_read(fs, fh, r, sizeof r, 0), 3100);
  int zeros = 1; for (int i = 0; i < 3000; i++) if (r[i]) zeros = 0;
  CHECK(zeros); CHECK(memcmp(r + 3000, w, 100) == 0);
  CHECK_EQ(hfsfs_release(fs, fh), 0);
  CHECK_EQ(hfsfs_truncate(fs, "/sparse", 10), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/sparse", &st), 0); CHECK_EQ(st.st_size, 10);
  CHECK_EQ(hfsfs_truncate(fs, "/sparse", 5000), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/sparse", &st), 0); CHECK_EQ(st.st_size, 5000);
  CHECK_EQ(hfsfs_openfile(fs, "/sparse", 0, &fh), 0);
  CHECK_EQ(hfsfs_read(fs, fh, r, 100, 4900), 100);
  zeros = 1; for (int i = 0; i < 100; i++) if (r[i]) zeros = 0;
  CHECK(zeros);
  hfsfs_release(fs, fh);
  done(fs, img);
}

static void finder_info(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  uint64_t fh; unsigned char fi[32] = { 0 }, back[32];
  CHECK_EQ(hfsfs_create(fs, "/Doc", &fh), 0); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_getxattr(fs, "/Doc", "com.apple.FinderInfo", back, sizeof back, 0), -ENOATTR);  /* all zero */
  memcpy(fi, "TEXTttxt", 8); fi[8] = 0x01; fi[9] = 0x00;   /* fdFlags: kHasBeenInited... arbitrary */
  fi[10] = 0x00; fi[11] = 0x40; fi[12] = 0x00; fi[13] = 0x20;   /* fdLocation v 64, h 32 */
  fi[16] = 0x12; fi[17] = 0x34;                                 /* FXInfo fdIconID */
  fi[28] = 0x00; fi[29] = 0x00; fi[30] = 0x00; fi[31] = 0x02;   /* fdPutAway */
  CHECK_EQ(hfsfs_setxattr(fs, "/Doc", "com.apple.FinderInfo", fi, 32, 0, 0), 0);
  CHECK_EQ(hfsfs_getxattr(fs, "/Doc", "com.apple.FinderInfo", NULL, 0, 0), 32);
  CHECK_EQ(hfsfs_getxattr(fs, "/Doc", "com.apple.FinderInfo", back, sizeof back, 0), 32);
  CHECK(memcmp(fi, back, 32) == 0);
  CHECK_EQ(hfsfs_setxattr(fs, "/Doc", "com.apple.FinderInfo", fi, 31, 0, 0), -ERANGE);
  CHECK_EQ(hfsfs_setxattr(fs, "/Doc", "user.other", fi, 3, 0, 0), -ENOTSUP);
  CHECK_EQ(hfsfs_mkdir(fs, "/Dir"), 0);
  unsigned char di[32] = { 0 }; di[0] = 0; di[1] = 10; di[8] = 0x40; di[9] = 0x00;   /* frRect top, frFlags */
  CHECK_EQ(hfsfs_setxattr(fs, "/Dir", "com.apple.FinderInfo", di, 32, 0, 0), 0);
  CHECK_EQ(hfsfs_getxattr(fs, "/Dir", "com.apple.FinderInfo", back, sizeof back, 0), 32);
  CHECK(memcmp(di, back, 32) == 0);
  hfsfs_close(fs); fs = NULL;
  hfsvol *v = hfs_mount(img, 0, HFS_MODE_RDONLY);
  if (v) {
    hfsdirent e; CHECK_EQ(hfs_stat(v, ":Doc", &e), 0);
    CHECK(memcmp(e.u.file.type, "TEXT", 4) == 0); CHECK(memcmp(e.u.file.creator, "ttxt", 4) == 0);
    CHECK_EQ(e.fdlocation.v, 64); CHECK_EQ(e.fdlocation.h, 32);
    hfs_umount(v);
  }
  CHECK_EQ(hfsfs_open(img, 0, &fs), 0);
  if (fs) {
    CHECK_EQ(hfsfs_getxattr(fs, "/Doc", "com.apple.FinderInfo", back, sizeof back, 0), 32);
    CHECK(memcmp(fi, back, 32) == 0);
    CHECK_EQ(hfsfs_removexattr(fs, "/Doc", "com.apple.FinderInfo"), 0);
    CHECK_EQ(hfsfs_getxattr(fs, "/Doc", "com.apple.FinderInfo", back, sizeof back, 0), -ENOATTR);
  }
  done(fs, img);
}

static void resource_fork(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  uint64_t fh; struct stat st; char list[128];
  unsigned char d[3000], rs[5000], back[5000]; pattern(d, sizeof d, 4); pattern(rs, sizeof rs, 5);
  CHECK_EQ(hfsfs_create(fs, "/App", &fh), 0);
  CHECK_EQ(hfsfs_write(fs, fh, d, sizeof d, 0), 3000);
  CHECK_EQ(hfsfs_release(fs, fh), 0);
  CHECK_EQ(hfsfs_listxattr(fs, "/App", list, sizeof list), 0);
  CHECK_EQ(hfsfs_getxattr(fs, "/App", "com.apple.ResourceFork", back, sizeof back, 0), -ENOATTR);
  /* written in two pieces, as macOS writes a large fork (position is the offset) */
  CHECK_EQ(hfsfs_setxattr(fs, "/App", "com.apple.ResourceFork", rs, 2000, 0, 0), 0);
  CHECK_EQ(hfsfs_setxattr(fs, "/App", "com.apple.ResourceFork", rs + 2000, 3000, 0, 2000), 0);
  CHECK_EQ(hfsfs_getxattr(fs, "/App", "com.apple.ResourceFork", NULL, 0, 0), 5000);
  CHECK_EQ(hfsfs_getxattr(fs, "/App", "com.apple.ResourceFork", back, sizeof back, 0), 5000);
  CHECK(memcmp(rs, back, 5000) == 0);
  CHECK_EQ(hfsfs_getxattr(fs, "/App", "com.apple.ResourceFork", back, 100, 4950), 50);
  CHECK(memcmp(rs + 4950, back, 50) == 0);
  CHECK_EQ(hfsfs_getxattr(fs, "/App", "com.apple.ResourceFork", back, 10, 0), -ERANGE);
  ssize_t ln = hfsfs_listxattr(fs, "/App", list, sizeof list);
  CHECK_EQ(ln, (ssize_t)sizeof "com.apple.ResourceFork"); CHECK(strcmp(list, "com.apple.ResourceFork") == 0);
  CHECK_EQ(hfsfs_getattr(fs, "/App", &st), 0); CHECK_EQ(st.st_size, 3000);   /* the data fork's size */
  unsigned char dd[3000]; CHECK_EQ(hfsfs_openfile(fs, "/App", 0, &fh), 0);
  CHECK_EQ(hfsfs_read(fs, fh, dd, sizeof dd, 0), 3000); CHECK(memcmp(d, dd, 3000) == 0); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_removexattr(fs, "/App", "com.apple.ResourceFork"), 0);
  CHECK_EQ(hfsfs_listxattr(fs, "/App", list, sizeof list), 0);
  CHECK_EQ(hfsfs_getxattr(fs, "/App", "com.apple.ResourceFork", back, sizeof back, 0), -ENOATTR);
  done(fs, img);
}

static void full_volume(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  static unsigned char w[1024 * 1024], r[1024 * 1024]; pattern(w, sizeof w, 6);
  uint64_t fh; struct stat st;
  CHECK_EQ(hfsfs_create(fs, "/big", &fh), 0);
  ssize_t n = hfsfs_write(fs, fh, w, sizeof w, 0);
  CHECK(n > 0 && n < (ssize_t)sizeof w);
  CHECK_EQ(hfsfs_write(fs, fh, w, 512, n), -ENOSPC);
  CHECK_EQ(hfsfs_release(fs, fh), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/big", &st), 0); CHECK_EQ(st.st_size, n);
  CHECK_EQ(hfsfs_openfile(fs, "/big", 0, &fh), 0);
  if (n > 0) { CHECK_EQ(hfsfs_read(fs, fh, r, (size_t)n, 0), n); CHECK(memcmp(w, r, (size_t)n) == 0); }
  hfsfs_release(fs, fh);
  struct statvfs sv; CHECK_EQ(hfsfs_statfs(fs, &sv), 0); CHECK(sv.f_bfree < 4);
  done(fs, img);
}

static void clean_bit_rules(void) {
  char img[1024]; hfsfs *fs = NULL;
  CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Classic"), 0);
  CHECK_EQ(clean_bit(img), 1);
  int clean = -1, fd = open(img, O_RDONLY);
  CHECK_EQ(vf_hfs_clean(fd, &clean), 0); CHECK_EQ(clean, 1); close(fd);
  CHECK_EQ(hfsfs_open(img, 1, &fs), 0);
  CHECK_EQ(clean_bit(img), 1);                    /* a read-only mount leaves the bit alone */
  if (fs) hfsfs_close(fs);
  CHECK_EQ(clean_bit(img), 1);
  CHECK_EQ(hfsfs_open(img, 0, &fs), 0);
  CHECK_EQ(clean_bit(img), 0);                    /* cleared before the first write */
  fd = open(img, O_RDONLY); CHECK_EQ(vf_hfs_clean(fd, &clean), 0); CHECK_EQ(clean, 0); close(fd);
  char vn[64]; CHECK_EQ(hfsfs_volname(fs, vn, sizeof vn), 0); CHECK(strcmp(vn, "Classic") == 0);
  /* a mount that never closes (a crash, a yanked disk) leaves the bit clear: read-write is refused, read-only works */
  hfsfs *again = NULL;
  CHECK_EQ(hfsfs_open(img, 0, &again), -EROFS); CHECK(again == NULL);
  CHECK_EQ(hfsfs_open(img, 1, &again), 0);
  if (again) hfsfs_close(again);
  CHECK_EQ(clean_bit(img), 0);
  if (fs) hfsfs_close(fs);
  CHECK_EQ(clean_bit(img), 1);
  CHECK_EQ(hfsimg_check(img), 0);
  fd = open(img, O_RDONLY); unsigned char z[512] = { 0 };
  int zf = open(img, O_WRONLY); if (zf >= 0) { CHECK_EQ(pwrite(zf, z, 512, 1024), 512); close(zf); }
  CHECK_EQ(vf_hfs_clean(fd, &clean), -EINVAL);    /* no MDB signature */
  close(fd);
  unlink(img);
}

/* closing writes everything else first, and the MDB that says "unmounted cleanly" last (the alternate MDB, in the
   volume's second-to-last sector, may follow it): an eject cut short never leaves a clean bit over a torn volume */
static void clean_bit_last(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  unsigned char w[40000]; pattern(w, sizeof w, 7); uint64_t fh;
  struct stat is; CHECK_EQ(stat(img, &is), 0);
  CHECK_EQ(hfsfs_mkdir(fs, "/F"), 0);
  CHECK_EQ(hfsfs_create(fs, "/F/Doc", &fh), 0);
  CHECK_EQ(hfsfs_write(fs, fh, w, sizeof w, 0), (ssize_t)sizeof w);
  CHECK_EQ(hfsfs_release(fs, fh), 0);
  nwrites = 0; tracing = 1;
  hfsfs_close(fs);
  tracing = 0;
  int clean_at = -1, last_other = -1;
  for (int i = 0; i < nwrites; i++) {
    if (writes[i].clean_mdb) { if (clean_at < 0) clean_at = i; }
    else if (writes[i].at != is.st_size - 1024) last_other = i;
  }
  CHECK(clean_at >= 0); CHECK(last_other < clean_at);
  done(NULL, img);
}

/* a sync puts every change on the disk, so a crash after it loses nothing */
static void sync_reaches_disk(void) {
  char img[1024], copy[1100]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  unsigned char w[30000], r[30000]; pattern(w, sizeof w, 9); uint64_t fh;
  CHECK_EQ(hfsfs_create(fs, "/Kept", &fh), 0);
  CHECK_EQ(hfsfs_write(fs, fh, w, sizeof w, 0), (ssize_t)sizeof w);
  CHECK_EQ(hfsfs_sync(fs), 0);
  /* the crash: copy the disk as it is now, the volume still open */
  snprintf(copy, sizeof copy, "%s.crash", img);
  int in = open(img, O_RDONLY), out = open(copy, O_WRONLY | O_CREAT | O_TRUNC, 0600); ssize_t k; char b[65536];
  while (in >= 0 && out >= 0 && (k = read(in, b, sizeof b)) > 0) CHECK_EQ(write(out, b, (size_t)k), k);
  if (in >= 0) close(in); if (out >= 0) close(out);
  hfsfs *after = NULL; struct stat st;
  CHECK_EQ(hfsfs_open(copy, 1, &after), 0);
  if (after) {
    CHECK_EQ(hfsfs_getattr(after, "/Kept", &st), 0); CHECK_EQ(st.st_size, (off_t)sizeof w);
    uint64_t rh; memset(r, 0, sizeof r);
    if (hfsfs_openfile(after, "/Kept", 0, &rh) == 0) {
      CHECK_EQ(hfsfs_read(after, rh, r, sizeof r, 0), (ssize_t)sizeof r); CHECK(memcmp(w, r, sizeof w) == 0);
      hfsfs_release(after, rh);
    } else CHECK(0);
    hfsfs_close(after);
  }
  unlink(copy);
  hfsfs_release(fs, fh);
  done(fs, img);
}

/* a full volume whose catalog cannot grow: a rename that needs a new catalog node fails, and loses nothing */
static void rename_on_a_full_catalog(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  static unsigned char big[65536]; uint64_t fh; struct stat st; char name[64], longer[64];
  CHECK_EQ(hfsfs_create(fs, "/fill", &fh), 0);
  for (off_t at = 0; hfsfs_write(fs, fh, big, sizeof big, at) == (ssize_t)sizeof big; at += sizeof big) {}
  hfsfs_release(fs, fh);
  int made = 0;
  for (; made < 5000; made++) {
    snprintf(name, sizeof name, "/%04d", made);
    if (hfsfs_create(fs, name, &fh) != 0) break;
    hfsfs_release(fs, fh);
  }
  CHECK(made > 0 && made < 5000);
  int refused = 0;
  for (int i = 0; i < made; i++) {
    snprintf(name, sizeof name, "/%04d", i);
    snprintf(longer, sizeof longer, "/%04d renamed to a longer name", i);
    int r = hfsfs_rename(fs, name, longer);
    if (r == 0) CHECK_EQ(hfsfs_getattr(fs, longer, &st), 0);
    else { refused++; CHECK_EQ(r, -ENOSPC); CHECK_EQ(hfsfs_getattr(fs, name, &st), 0); }
  }
  CHECK(refused > 0);  /* the catalog did fill */
  done(fs, img);
}

/* a rename that replaces something clears the destination first; when the rename itself then
 * fails, the destination must still be there (here: a folder moved into its own subfolder, over an empty folder) */
static void a_failed_replacing_rename_keeps_the_destination(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  struct stat st;
  CHECK_EQ(hfsfs_mkdir(fs, "/Outer"), 0);
  CHECK_EQ(hfsfs_mkdir(fs, "/Outer/Inner"), 0);
  CHECK_EQ(hfsfs_mkdir(fs, "/Outer/Inner/Empty"), 0);
  CHECK(hfsfs_rename(fs, "/Outer", "/Outer/Inner/Empty") < 0);
  CHECK_EQ(hfsfs_getattr(fs, "/Outer/Inner/Empty", &st), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/Outer", &st), 0);
  done(fs, img);
}

/* names at HFS's 31-byte limit, as macOS sends them (decomposed): 31 MacRoman bytes work, 32 do not */
static void names_at_the_limit(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  uint64_t fh; struct stat st;
  char n31[40] = "/", n31nfd[40] = "/", n32nfd[40] = "/";
  memset(n31 + 1, 'a', 31);
  memset(n31nfd + 1, 'b', 30); memcpy(n31nfd + 31, "e\xcc\x81", 4);   /* 30 + e-acute: 33 bytes, 31 in MacRoman */
  memset(n32nfd + 1, 'c', 31); memcpy(n32nfd + 32, "e\xcc\x81", 4);   /* 32 in MacRoman */
  CHECK_EQ(hfsfs_create(fs, n31, &fh), 0); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_create(fs, n31nfd, &fh), 0); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_getattr(fs, n31nfd, &st), 0);
  CHECK_EQ(hfsfs_create(fs, n32nfd, &fh), -ENAMETOOLONG);
  CHECK_EQ(hfsfs_rename(fs, n31, n32nfd), -ENAMETOOLONG);
  CHECK_EQ(hfsfs_getattr(fs, n31, &st), 0);
  CHECK_EQ(hfsfs_mkdir(fs, n32nfd), -ENAMETOOLONG);
  struct listing l = { 0 }; CHECK_EQ(hfsfs_readdir(fs, "/", fill, &l), 0); CHECK_EQ(l.n, 2);
  done(fs, img);
}

/* one file open twice for writing, and its data written while another handle sets its resource fork (as ditto
   does): each sees the other's writes, and neither undoes the other */
static void same_file_twice(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  unsigned char a[5000], b[5000], rf[7000], r[10000]; pattern(a, sizeof a, 11); pattern(b, sizeof b, 12); pattern(rf, sizeof rf, 13);
  uint64_t h1, h2; struct stat st;
  CHECK_EQ(hfsfs_create(fs, "/Twice", &h1), 0);
  CHECK_EQ(hfsfs_openfile(fs, "/Twice", 1, &h2), 0);
  CHECK_EQ(hfsfs_write(fs, h1, a, sizeof a, 0), (ssize_t)sizeof a);
  CHECK_EQ(hfsfs_write(fs, h2, b, sizeof b, 5000), (ssize_t)sizeof b);
  CHECK_EQ(hfsfs_read(fs, h1, r, sizeof r, 0), 10000); CHECK(memcmp(r, a, 5000) == 0 && memcmp(r + 5000, b, 5000) == 0);
  CHECK_EQ(hfsfs_setxattr(fs, "/Twice", "com.apple.ResourceFork", rf, sizeof rf, 0, 0), 0);
  CHECK_EQ(hfsfs_write(fs, h1, a, 100, 10000), 100);
  CHECK_EQ(hfsfs_release(fs, h2), 0);
  CHECK_EQ(hfsfs_release(fs, h1), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/Twice", &st), 0); CHECK_EQ(st.st_size, 10100);
  unsigned char back[7000];
  CHECK_EQ(hfsfs_getxattr(fs, "/Twice", "com.apple.ResourceFork", back, sizeof back, 0), 7000); CHECK(memcmp(back, rf, 7000) == 0);
  hfsfs_close(fs); fs = NULL;
  CHECK_EQ(hfsfs_open(img, 1, &fs), 0);
  if (fs) {
    uint64_t h; CHECK_EQ(hfsfs_openfile(fs, "/Twice", 0, &h), 0);
    CHECK_EQ(hfsfs_read(fs, h, r, sizeof r, 0), 10000); CHECK(memcmp(r, a, 5000) == 0 && memcmp(r + 5000, b, 5000) == 0);
    hfsfs_release(fs, h);
    CHECK_EQ(hfsfs_getxattr(fs, "/Twice", "com.apple.ResourceFork", back, sizeof back, 0), 7000); CHECK(memcmp(back, rf, 7000) == 0);
  }
  done(fs, img);
}

/* modification times: set, left alone, or now, in both encodings FUSE may use (macOS's -1/-2 and Linux's) */
/* spec: VM run 2026-11-28 -- a mount by root opens the device, drops to _vintagefs, then opens "/dev/fd/N", which macOS
 *       checks against the device's own permissions: the descriptor is duplicated, never reopened by path */
static void a_descriptor_after_access_is_gone(void) {
  char img[1024], fdp[32]; hfsfs *fs = NULL; uint64_t fh;
  if (hfsimg_make(img, sizeof img, 800 * 1024, "Classic")) { CHECK(0); return; }
  int fd = open(img, O_RDWR); CHECK(fd >= 0);
  CHECK_EQ(chmod(img, 0), 0);
  snprintf(fdp, sizeof fdp, "/dev/fd/%d", fd);
  if (geteuid() != 0) CHECK(open(fdp, O_RDWR) < 0);          /* what the drop meets: the path is refused */
  CHECK_EQ(hfsfs_open(fdp, 0, &fs), 0);
  if (fs) {
    CHECK_EQ(hfsfs_create(fs, "/After the drop", &fh), 0);
    CHECK_EQ(hfsfs_write(fs, fh, "x", 1, 0), 1);
    CHECK_EQ(hfsfs_release(fs, fh), 0);
    CHECK_EQ(hfsfs_sync(fs), 0);
    hfsfs_close(fs);
  }
  close(fd);
  CHECK_EQ(chmod(img, 0600), 0);
  CHECK_EQ(clean_bit(img), 1);
  CHECK_EQ(hfsimg_check(img), 0);
  unlink(img);
}

static void times(void) {
  char img[1024]; hfsfs *fs = fresh(img, sizeof img, 800 * 1024); if (!fs) return;
  uint64_t fh; struct stat st;
  CHECK_EQ(hfsfs_create(fs, "/t", &fh), 0); hfsfs_release(fs, fh);
  struct timespec tv[2] = { { 0, 0 }, { 1000000000, 0 } };   /* 2001-09-09 */
  CHECK_EQ(hfsfs_utimens(fs, "/t", tv), 0);
  CHECK_EQ(hfsfs_getattr(fs, "/t", &st), 0); CHECK_EQ(st.st_mtime, 1000000000);
  long omit[] = { -2, (1L << 30) - 2L }, now[] = { -1, (1L << 30) - 1L };
  for (int i = 0; i < 2; i++) {
    tv[1].tv_sec = 5; tv[1].tv_nsec = omit[i];
    CHECK_EQ(hfsfs_utimens(fs, "/t", tv), 0);
    CHECK_EQ(hfsfs_getattr(fs, "/t", &st), 0); CHECK_EQ(st.st_mtime, 1000000000);
  }
  for (int i = 0; i < 2; i++) {
    tv[1].tv_sec = 5; tv[1].tv_nsec = now[i];
    time_t before = time(NULL);
    CHECK_EQ(hfsfs_utimens(fs, "/t", tv), 0);
    CHECK_EQ(hfsfs_getattr(fs, "/t", &st), 0); CHECK(st.st_mtime >= before && st.st_mtime <= time(NULL) + 1);
    tv[1].tv_sec = 1000000000; tv[1].tv_nsec = 0; hfsfs_utimens(fs, "/t", tv);
  }
  done(fs, img);
}

int main(void) {
  files_and_folders(); names_and_listing(); renames(); writes_past_the_end_and_truncate(); finder_info();
  resource_fork(); full_volume(); clean_bit_rules(); times(); clean_bit_last(); sync_reaches_disk(); rename_on_a_full_catalog(); names_at_the_limit(); same_file_twice();
  a_descriptor_after_access_is_gone(); a_failed_replacing_rename_keeps_the_destination();
  return CHECK_DONE();
}
