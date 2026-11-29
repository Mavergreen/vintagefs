/* platform: host-agnostic -- the checker's structural check: volumes libhfs wrote check sound, and each kind of damage
 *           is found and named */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "check.h"
#include "hfsimg.h"
#include "hfs/hfsfs.h"
#include "hfs/verify.h"

/* platform: classic HFS's MDB is at byte 1024: drNmFls 12, drVBMSt 14, drNmAlBlks 18, drAlBlkSiz 20, drAlBlSt 28,
 *           drFreeBks 34, drFilCnt 84; a catalog file record's filFlNum is at 20, filLgLen 26, filPyLen 30, filExtRec
 *           74; a folder record's dirVal at 4 and dirDirID at 6; a thread's thdParID at 10 */
#define MDB 1024

static char said[8192];
static void say(void *ctx, const char *p) { (void)ctx; strncat(said, p, sizeof said - strlen(said) - 2); strcat(said, "\n"); }

static int verify(const char *img) {
  said[0] = 0;
  int fd = open(img, O_RDONLY);
  if (fd < 0) return -999;
  int r = vf_verify(fd, say, NULL);
  close(fd);
  return r;
}

static unsigned get(const char *img, off_t at, int n) {
  unsigned char b[4] = { 0 }; int fd = open(img, O_RDONLY);
  if (fd >= 0) { if (pread(fd, b, (size_t)n, at) != n) memset(b, 0, 4); close(fd); }
  unsigned v = 0; for (int i = 0; i < n; i++) v = v << 8 | b[i];
  return v;
}
static void put(const char *img, off_t at, int n, unsigned v) {
  unsigned char b[4]; for (int i = n - 1; i >= 0; i--) { b[i] = (unsigned char)v; v >>= 8; }
  int fd = open(img, O_RDWR); CHECK(fd >= 0 && pwrite(fd, b, (size_t)n, at) == n); if (fd >= 0) close(fd);
}

/* the data of the catalog leaf record named NAME in folder PARENT: its offset in the image, or -1 */
static off_t record(const char *img, unsigned parent, const char *name) {
  int fd = open(img, O_RDONLY); off_t found = -1;
  if (fd < 0) return -1;
  off_t size = lseek(fd, 0, SEEK_END);
  unsigned char *all = malloc((size_t)size);
  if (all && pread(fd, all, (size_t)size, 0) == size) {
    size_t n = strlen(name);
    unsigned char key[40] = { (unsigned char)(6 + n), 0, (unsigned char)(parent >> 24), (unsigned char)(parent >> 16),
                              (unsigned char)(parent >> 8), (unsigned char)parent, (unsigned char)n };
    memcpy(key + 7, name, n);
    /* platform: libhfs pads a key's length byte to make the key end on an even byte */
    for (off_t i = 0; i + 7 + (off_t)n < size; i++)
      if (memcmp(all + i + 1, key + 1, 6 + n) == 0 && (all[i] == 6 + n || all[i] == 7 + n)) {
        found = i + ((1 + all[i] + 1) & ~1); break;
      }
  }
  free(all); close(fd);
  return found;
}

static void copy(const char *from, char *to, size_t n) {
  snprintf(to, n, "%s.copy", from);
  int in = open(from, O_RDONLY), out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0600); char b[65536]; ssize_t k;
  while (in >= 0 && out >= 0 && (k = read(in, b, sizeof b)) > 0) CHECK_EQ(write(out, b, (size_t)k), k);
  if (in >= 0) close(in);
  if (out >= 0) close(out);
}

/* folders, files with both forks, enough files to split the catalog, some deleted again */
static int build(char *img, size_t n) {
  hfsfs *fs = NULL; uint64_t fh; static unsigned char d[20000]; char p[64];
  for (size_t i = 0; i < sizeof d; i++) d[i] = (unsigned char)(i * 7);
  if (hfsimg_make(img, n, 800 * 1024, "Sound") || hfsfs_open(img, 0, &fs)) return -1;
  CHECK_EQ(hfsfs_mkdir(fs, "/Folder"), 0);
  CHECK_EQ(hfsfs_create(fs, "/Folder/Doc", &fh), 0);
  CHECK_EQ(hfsfs_write(fs, fh, d, sizeof d, 0), (ssize_t)sizeof d); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_setxattr(fs, "/Folder/Doc", VF_XATTR_RESOURCEFORK, d, 7000, 0, 0), 0);
  CHECK_EQ(hfsfs_create(fs, "/Other", &fh), 0);
  CHECK_EQ(hfsfs_write(fs, fh, d, 3000, 0), 3000); hfsfs_release(fs, fh);
  CHECK_EQ(hfsfs_mkdir(fs, "/Folder/Inner"), 0);
  for (int i = 0; i < 120; i++) {
    snprintf(p, sizeof p, "/Folder/Inner/file number %03d", i);
    CHECK_EQ(hfsfs_create(fs, p, &fh), 0);
    CHECK_EQ(hfsfs_write(fs, fh, d, (size_t)(i % 5) * 600, 0), (ssize_t)(i % 5) * 600); hfsfs_release(fs, fh);
  }
  for (int i = 0; i < 120; i += 3) { snprintf(p, sizeof p, "/Folder/Inner/file number %03d", i); CHECK_EQ(hfsfs_unlink(fs, p), 0); }
  hfsfs_close(fs);
  return 0;
}

static void sound(void) {
  char img[1024];
  CHECK_EQ(hfsimg_make(img, sizeof img, 800 * 1024, "Fresh"), 0);
  CHECK_EQ(verify(img), 0); CHECK(said[0] == 0);
  unlink(img);
  CHECK_EQ(build(img, sizeof img), 0);
  CHECK_EQ(verify(img), 0); if (said[0]) printf("%s", said);
  int problems = -1; CHECK_EQ(vf_check(img, &problems), 0); CHECK_EQ(problems, 0);
  unlink(img);
}

/* each damage: a copy of the built volume, poked, and the sentence the checker must say */
static void damage(void) {
  char img[1024], c[1100];
  if (build(img, sizeof img)) { CHECK(0); return; }
  unsigned alblksz = get(img, MDB + 20, 4), alblst = get(img, MDB + 28, 2), vbmst = get(img, MDB + 14, 2);
  unsigned nmalblks = get(img, MDB + 18, 2);
  off_t folder = record(img, 2, "Folder"), other = record(img, 2, "Other");
  CHECK(folder > 0 && other > 0); if (folder <= 0 || other <= 0) return;
  unsigned folder_id = get(img, folder + 6, 4);
  off_t doc = record(img, folder_id, "Doc"); CHECK(doc > 0); if (doc <= 0) return;
  unsigned doc_start = get(img, doc + 74, 2);
  off_t vbm_byte = (off_t)vbmst * 512 + doc_start / 8; unsigned bit = 0x80u >> (doc_start % 8);
  struct { const char *what; off_t at; int n; unsigned v; const char *says; } cases[] = {
    { "a used block free in the bitmap", vbm_byte, 1, get(img, vbm_byte, 1) & ~bit, "in use but free in the bitmap" },
    { "the free count off by one", MDB + 34, 2, get(img, MDB + 34, 2) + 1, "free block count" },
    { "the file count off by one", MDB + 84, 4, get(img, MDB + 84, 4) + 1, "file count" },
    { "the root's file count off by one", MDB + 12, 2, get(img, MDB + 12, 2) + 1, "files in the root" },
    { "an extent past the volume's end", doc + 74, 2, nmalblks - 1, "outside the volume" },
    { "two files on one block", other + 74, 2, doc_start, "more than one" },
    { "a physical length that is not the extents'", doc + 30, 4, get(img, doc + 30, 4) + alblksz, "physical length" },
    { "a logical length past the physical", doc + 26, 4, get(img, doc + 30, 4) + 1, "logical length" },
    { "a folder's valence off by one", folder + 4, 2, get(img, folder + 4, 2) + 1, "valence" },
    /* platform: "Doc"'s key is 10 bytes (libhfs pads its length byte to 9), its parent ID 2 bytes in */
    { "a file in a folder that is not there", doc - 10 + 2, 4, 9999, "parent" },
    { "a record out of order", other - 5, 1, 'A', "out of order" },
    /* spec: 2026-11-27-vintagefs-design.md -- the emulator gate: Mac OS 9's Disk First Aid requires a file record's
     *       filStBlk (data 24) and filRStBlk (data 34) to be 0 ("Reserved fields in the catalog record have incorrect
     *       data"), as 10.9's fsck_hfs does */
    { "a file's data first-block field set", doc + 24, 2, 5, "Reserved fields" },
    { "a file's resource first-block field set", doc + 34, 2, 5, "Reserved fields" },
  };
  (void)alblst;
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    copy(img, c, sizeof c);
    put(c, cases[i].at, cases[i].n, cases[i].v);
    int r = verify(c);
    if (r < 1 || !strstr(said, cases[i].says)) {
      printf("damage \"%s\": %d problems, want one saying \"%s\":\n%s", cases[i].what, r, cases[i].says, said);
      CHECK(0);
    }
    unlink(c);
  }
  /* a folder's thread record pointing at the wrong parent */
  copy(img, c, sizeof c);
  off_t thread = record(c, folder_id, "");
  CHECK(thread > 0); if (thread > 0) put(c, thread + 10, 4, 77);
  CHECK(verify(c) >= 1 && strstr(said, "thread"));
  unlink(c);
  unlink(img);
}

int main(void) {
  sound(); damage();
  return CHECK_DONE();
}
