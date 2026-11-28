/* platform: host-agnostic -- hfsfs.h: a classic HFS volume served by UTF-8 path, over libhfs */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/xattr.h>
#include <syslog.h>
#include <unistd.h>
#include "hfsfs.h"
#include "devopen.h"
#include "finfo.h"
#include "names.h"

#ifndef ENOATTR
#define ENOATTR ENODATA  /* platform: Linux names macOS's ENOATTR ENODATA */
#endif
/* platform: "now" and "leave alone" in a timespec are -1 and -2 on macOS (10.13 and later; the 10.9 SDK has neither)
 *           and (1 << 30) - 1 and - 2 on Linux and in libfuse; neither is a nanosecond count, so both are accepted */
static int is_now(long ns) { return ns == -1 || ns == (1L << 30) - 1L; }
static int is_omit(long ns) { return ns == -2 || ns == (1L << 30) - 2L; }

/* platform: libhfs keeps process-wide state (its error string, the mounted-volume list), so one lock serves every
 *           volume rather than one each */
static pthread_mutex_t vf_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK() pthread_mutex_lock(&vf_lock)
#define UNLOCK() pthread_mutex_unlock(&vf_lock)

/* spec: Inside Macintosh: Files 2-58 -- an HFS fork's length is a signed 32-bit LongInt */
#define VF_MAX_FORK 0x7fffffffL

struct hfsfs { hfsvol *vol; int readonly; int syncfd; };

static int err(void) { return errno ? -errno : -EIO; }

/* "/a/b" (UTF-8, as FUSE gives it) as libhfs's ":a:b" (MacRoman), into OUT of at least strlen(path) + 2 bytes */
static int macpath(const char *path, char *out) {
  size_t o = 0;
  out[o++] = ':';
  const char *p = path;
  while (*p == '/') p++;
  while (*p) {
    const char *e = strchr(p, '/'); size_t len = e ? (size_t)(e - p) : strlen(p);
    char comp[NAME_MAX * 4 + 1];
    if (len >= sizeof comp) return -ENAMETOOLONG;
    memcpy(comp, p, len); comp[len] = 0;
    unsigned char mac[VF_NAME_MAX]; size_t n = 0;
    int r = vf_name_from_utf8(comp, mac, &n);
    if (r < 0) return r;
    if (o > 1) out[o++] = ':';
    memcpy(out + o, mac, n); o += n;
    p += len;
    while (*p == '/') p++;
  }
  out[o] = 0;
  return 0;
}

#define MACPATH(var, path) \
  char var[strlen(path) + 2]; \
  { int _r = macpath(path, var); if (_r < 0) return _r; }

static void fill_stat(const hfsdirent *e, struct stat *st) {
  memset(st, 0, sizeof *st);
  st->st_ino = (ino_t)e->cnid;
  st->st_uid = getuid(); st->st_gid = getgid();
  if (e->flags & HFS_ISDIR) {
    st->st_mode = S_IFDIR | 0755; st->st_nlink = 2;
  } else {
    st->st_mode = S_IFREG | ((e->flags & HFS_ISLOCKED) ? 0444 : 0644); st->st_nlink = 1;
    st->st_size = (off_t)e->u.file.dsize;
    st->st_blocks = (blkcnt_t)((e->u.file.dsize + e->u.file.rsize + 511) / 512);
  }
  st->st_blksize = 4096;
  st->st_mtime = st->st_ctime = st->st_atime = e->mddate;
#ifdef __APPLE__
  st->st_birthtime = e->crdate;
#endif
}

int vf_hfs_clean(int fd, int *clean) {
  unsigned char m[512];
  ssize_t n = pread(fd, m, sizeof m, 1024);
  if (n < 0) return -errno;
  if (n != (ssize_t)sizeof m || m[0] != 'B' || m[1] != 'D') return -EINVAL;
  /* spec: Inside Macintosh: Files 2-60 -- drAtrb at MDB offset 10, bit 8 kHFSVolumeUnmountedBit */
  *clean = (m[10] << 8 | m[11]) >> 8 & 1;
  return 0;
}

int hfsfs_open(const char *device, int readonly, hfsfs **out) {
  *out = NULL;
  if (!readonly) {
    int fd = vf_open_device(device, O_RDONLY), clean = 0;
    if (fd < 0) return -errno;
    int r = vf_hfs_clean(fd, &clean);
    close(fd);
    if (r < 0) return r;
    /* libhfs would repair a dirty volume's bitmap as it mounted read-write; that is the checker's job, and a dirty
       volume mounts read-only until it is repaired (spec: 2026-11-27-vintagefs-design.md goal 2) */
    if (!clean) return -EROFS;
  }
  hfsfs *fs = calloc(1, sizeof *fs);
  if (!fs) return -ENOMEM;
  LOCK();
  errno = 0;
  fs->vol = hfs_mount(device, 0, readonly ? HFS_MODE_RDONLY : HFS_MODE_RDWR);
  int r = fs->vol ? 0 : err();
  if (r == 0 && !readonly && (r = vf_mark_in_use(fs->vol)) < 0) hfs_umount(fs->vol);
  UNLOCK();
  if (r < 0) { free(fs); return r; }
  fs->readonly = readonly;
  /* platform: libhfs keeps its descriptor to itself; any descriptor on the same device fsyncs it */
  fs->syncfd = readonly ? -1 : vf_open_device(device, O_RDONLY);
  *out = fs;
  return 0;
}

/* LOCK held */
static int sync_locked(hfsfs *fs) {
  if (fs->readonly) return 0;
  errno = 0;
  if (hfs_flush(fs->vol) < 0) return err();
  return fs->syncfd >= 0 && fsync(fs->syncfd) < 0 ? -errno : 0;
}

void hfsfs_close(hfsfs *fs) {
  LOCK();
  /* platform: libhfs flushes its cache in block order at unmount, and the MDB (block 2) would go before the catalog
     and data it vouches for: so everything else goes first, under an MDB that still says "in use", then the
     clean one */
  int r = sync_locked(fs);
  if (r < 0) syslog(LOG_ERR, "close: could not write the volume (%s): leaving it marked in use", strerror(-r));
  else hfs_umount(fs->vol);
  if (fs->syncfd >= 0) { fsync(fs->syncfd); close(fs->syncfd); }
  UNLOCK();
  free(fs);
}

int hfsfs_sync(hfsfs *fs) {
  LOCK();
  int r = sync_locked(fs);
  UNLOCK();
  return r;
}

int hfsfs_getattr(hfsfs *fs, const char *path, struct stat *st) {
  MACPATH(mp, path);
  hfsdirent e;
  LOCK(); errno = 0;
  int r = hfs_stat(fs->vol, mp, &e) == -1 ? err() : 0;
  UNLOCK();
  if (r == 0) fill_stat(&e, st);
  return r;
}

int hfsfs_readdir(hfsfs *fs, const char *path, int (*fill)(void *, const char *, const struct stat *), void *ctx) {
  MACPATH(mp, path);
  LOCK(); errno = 0;
  hfsdir *d = hfs_opendir(fs->vol, mp);
  int r = d ? 0 : err();
  hfsdirent e;
  while (d && hfs_readdir(d, &e) == 0) {
    char name[VF_NAME_MAX * 5 + 1]; struct stat st;
    if (vf_name_to_utf8((const unsigned char *)e.name, strlen(e.name), name, sizeof name) < 0) continue;
    fill_stat(&e, &st);
    if (fill(ctx, name, &st)) break;
  }
  if (d) hfs_closedir(d);
  UNLOCK();
  return r;
}

static int simple(hfsfs *fs, const char *path, int (*op)(hfsvol *, const char *)) {
  MACPATH(mp, path);
  LOCK(); errno = 0;
  int r = op(fs->vol, mp) == -1 ? err() : 0;
  UNLOCK();
  return r;
}

int hfsfs_mkdir(hfsfs *fs, const char *path) { return simple(fs, path, hfs_mkdir); }
int hfsfs_rmdir(hfsfs *fs, const char *path) { return simple(fs, path, hfs_rmdir); }
int hfsfs_unlink(hfsfs *fs, const char *path) { return simple(fs, path, hfs_delete); }

/* removes the entry at MP, a folder (it must be empty) or a file */
static int remove_entry(hfsvol *vol, const char *mp, int isdir) {
  return (isdir ? hfs_rmdir(vol, mp) : hfs_delete(vol, mp)) == -1 ? err() : 0;
}

int hfsfs_rename(hfsfs *fs, const char *from, const char *to) {
  MACPATH(mf, from);
  MACPATH(mt, to);
  hfsdirent s, d;
  int r = 0;
  LOCK(); errno = 0;
  if (hfs_stat(fs->vol, mf, &s) == -1) r = err();
  else if (hfs_stat(fs->vol, mt, &d) == 0 && d.cnid != s.cnid) {
    /* POSIX rename replaces the destination; libhfs's refuses it, or moves into a folder. The same entry under
       another case of its name is a rename, never a replacement. The destination is moved aside, not removed,
       until the rename has worked, so a rename that fails leaves it where it was. */
    int isdir = (d.flags & HFS_ISDIR) != 0;
    if (isdir && !(s.flags & HFS_ISDIR)) r = -EISDIR;
    else if (isdir && d.u.dir.valence) r = -ENOTEMPTY;
    else if (!isdir && (s.flags & HFS_ISDIR)) r = -ENOTDIR;
    else {
      const char *colon = strrchr(mt, ':');
      size_t plen = (size_t)(colon - mt);
      char aside[plen + 32];
      hfsdirent x;
      for (unsigned k = 0; ; k++) {
        snprintf(aside, sizeof aside, "%.*s%svintagefs-%lu-%u", (int)plen, mt, plen ? ":" : "", d.cnid, k);
        if (hfs_stat(fs->vol, aside, &x) == -1) break;
      }
      errno = 0;
      if (hfs_rename(fs->vol, mt, aside) == -1) r = err();
      else if (hfs_rename(fs->vol, mf, mt) == -1) {
        r = err();
        hfs_rename(fs->vol, aside, mt);
      } else if ((r = remove_entry(fs->vol, aside, isdir)) < 0) {
        /* the replaced entry cannot go (a file still open, say): undo, and refuse the rename as before */
        hfs_rename(fs->vol, mt, mf);
        hfs_rename(fs->vol, aside, mt);
      }
      UNLOCK();
      return r;
    }
  }
  if (r == 0 && hfs_rename(fs->vol, mf, mt) == -1) r = err();
  UNLOCK();
  return r;
}

int hfsfs_create(hfsfs *fs, const char *path, uint64_t *fh) {
  MACPATH(mp, path);
  LOCK(); errno = 0;
  /* a new file has no type or creator until Finder info says so, as on HFS+ */
  hfsfile *f = hfs_create(fs->vol, mp, "\0\0\0\0", "\0\0\0\0");
  int r = f ? 0 : err();
  UNLOCK();
  if (f) *fh = (uint64_t)(uintptr_t)f;
  return r;
}

int hfsfs_openfile(hfsfs *fs, const char *path, int writable, uint64_t *fh) {
  MACPATH(mp, path);
  if (writable && fs->readonly) return -EROFS;
  LOCK(); errno = 0;
  hfsfile *f = hfs_open(fs->vol, mp);
  int r = f ? 0 : err();
  UNLOCK();
  if (f) *fh = (uint64_t)(uintptr_t)f;
  return r;
}

int hfsfs_release(hfsfs *fs, uint64_t fh) {
  (void)fs;
  LOCK(); errno = 0;
  int r = hfs_close((hfsfile *)(uintptr_t)fh) == -1 ? err() : 0;
  UNLOCK();
  return r;
}

static ssize_t read_at(hfsfile *f, void *buf, size_t n, off_t off) {
  if (off > VF_MAX_FORK) return 0;
  if ((unsigned long)hfs_seek(f, (long)off, HFS_SEEK_SET) != (unsigned long)off) return 0;  /* past the end */
  unsigned long got = hfs_read(f, buf, n);
  return got == (unsigned long)-1 ? err() : (ssize_t)got;
}

/* fills from the end of F's current fork to OFF with zeros; 0 or -errno */
static int zero_to(hfsfile *f, off_t off) {
  static const unsigned char zeros[4096];
  unsigned long end = hfs_seek(f, 0, HFS_SEEK_END);
  if (end == (unsigned long)-1) return err();
  while ((off_t)end < off) {
    unsigned long chunk = (unsigned long)(off - (off_t)end) < sizeof zeros ? (unsigned long)(off - (off_t)end) : sizeof zeros;
    unsigned long w = hfs_write(f, zeros, chunk);
    if (w == (unsigned long)-1) return err();
    if (w < chunk) return -ENOSPC;
    end += w;
  }
  return 0;
}

static ssize_t write_at(hfsfile *f, const void *buf, size_t n, off_t off) {
  if (off < 0 || off > VF_MAX_FORK || (off_t)n > VF_MAX_FORK - off) return -EFBIG;
  int r = zero_to(f, off);
  if (r < 0) return r;
  if ((unsigned long)hfs_seek(f, (long)off, HFS_SEEK_SET) != (unsigned long)off) return -EIO;
  if (n == 0) return 0;
  unsigned long w = hfs_write(f, buf, n);
  return w == (unsigned long)-1 ? err() : (ssize_t)w;
}

ssize_t hfsfs_read(hfsfs *fs, uint64_t fh, void *buf, size_t n, off_t off) {
  (void)fs;
  LOCK(); errno = 0;
  ssize_t r = read_at((hfsfile *)(uintptr_t)fh, buf, n, off);
  UNLOCK();
  return r;
}

ssize_t hfsfs_write(hfsfs *fs, uint64_t fh, const void *buf, size_t n, off_t off) {
  if (fs->readonly) return -EROFS;
  LOCK(); errno = 0;
  ssize_t r = write_at((hfsfile *)(uintptr_t)fh, buf, n, off);
  UNLOCK();
  return r;
}

/* sets F's current fork to SIZE: shortened, or lengthened with zeros; 0 or -errno */
static int set_length(hfsfile *f, off_t size) {
  if (size < 0 || size > VF_MAX_FORK) return -EFBIG;
  unsigned long end = hfs_seek(f, 0, HFS_SEEK_END);
  if (end == (unsigned long)-1) return err();
  if ((off_t)end > size) return hfs_truncate(f, (unsigned long)size) == -1 ? err() : 0;
  return zero_to(f, size);
}

/* opens PATH's fork (0 data, 1 resource) under the lock; NULL with *R set on failure */
static hfsfile *open_fork(hfsfs *fs, const char *mp, int fork, int *r) {
  errno = 0;
  hfsfile *f = hfs_open(fs->vol, mp);
  if (!f) { *r = err(); return NULL; }
  if (fork && hfs_setfork(f, 1) == -1) { *r = err(); hfs_close(f); return NULL; }
  *r = 0;
  return f;
}

int hfsfs_truncate(hfsfs *fs, const char *path, off_t size) {
  MACPATH(mp, path);
  if (fs->readonly) return -EROFS;
  int r;
  LOCK();
  hfsfile *f = open_fork(fs, mp, 0, &r);
  if (f) {
    r = set_length(f, size);
    if (hfs_close(f) == -1 && r == 0) r = err();
  }
  UNLOCK();
  return r;
}

static int is_zero(const unsigned char *p, size_t n) { for (size_t i = 0; i < n; i++) if (p[i]) return 0; return 1; }

/* the resource fork's length (0 for a folder); -errno */
static long rsrc_len(hfsfs *fs, const char *mp) {
  hfsdirent e;
  errno = 0;
  if (hfs_stat(fs->vol, mp, &e) == -1) return err();
  return (e.flags & HFS_ISDIR) ? 0 : (long)e.u.file.rsize;
}

ssize_t hfsfs_getxattr(hfsfs *fs, const char *path, const char *name, void *buf, size_t n, uint32_t position) {
  MACPATH(mp, path);
  ssize_t r;
  LOCK();
  if (strcmp(name, VF_XATTR_FINDERINFO) == 0) {
    unsigned char fi[32];
    r = vf_finfo_get(fs->vol, mp, fi);
    if (r == 0) {
      if (is_zero(fi, 32)) r = -ENOATTR;
      else if (!buf || n == 0) r = 32;
      else if (n < 32) r = -ERANGE;
      else { memcpy(buf, fi, 32); r = 32; }
    }
  } else if (strcmp(name, VF_XATTR_RESOURCEFORK) == 0) {
    long len = rsrc_len(fs, mp);
    if (len < 0) r = len;
    else if (len == 0) r = -ENOATTR;
    else if (!buf || n == 0) r = len;
    else if (position == 0 && n < (size_t)len) r = -ERANGE;
    else if (position >= (uint32_t)len) r = 0;
    else {
      int e; hfsfile *f = open_fork(fs, mp, 1, &e);
      r = f ? read_at(f, buf, n, (off_t)position) : e;
      if (f) hfs_close(f);
    }
  } else r = -ENOTSUP;
  UNLOCK();
  return r;
}

int hfsfs_setxattr(hfsfs *fs, const char *path, const char *name, const void *buf, size_t n, int flags, uint32_t position) {
  MACPATH(mp, path);
  if (strcmp(name, VF_XATTR_FINDERINFO) != 0 && strcmp(name, VF_XATTR_RESOURCEFORK) != 0) return -ENOTSUP;
  if (fs->readonly) return -EROFS;
  int r;
  LOCK();
  if (strcmp(name, VF_XATTR_FINDERINFO) == 0) {
    unsigned char fi[32];
    /* platform: macOS's hfs refuses a FinderInfo value of any size but 32 with ERANGE */
    if (n != 32 || position != 0) r = -ERANGE;
    else if ((r = vf_finfo_get(fs->vol, mp, fi)) == 0) {
      if ((flags & XATTR_CREATE) && !is_zero(fi, 32)) r = -EEXIST;
      else if ((flags & XATTR_REPLACE) && is_zero(fi, 32)) r = -ENOATTR;
      else r = vf_finfo_set(fs->vol, mp, buf);
    }
  } else {
    long len = rsrc_len(fs, mp);
    hfsdirent e;
    if (len < 0) r = (int)len;
    else if (hfs_stat(fs->vol, mp, &e) == 0 && (e.flags & HFS_ISDIR)) r = -EPERM;  /* folders have no forks */
    else if ((flags & XATTR_CREATE) && len > 0) r = -EEXIST;
    else if ((flags & XATTR_REPLACE) && len == 0) r = -ENOATTR;
    else {
      hfsfile *f = open_fork(fs, mp, 1, &r);
      if (f) {
        /* a value set at position 0 replaces the fork; later positions continue it (how macOS writes a large one) */
        if (position == 0) r = set_length(f, 0);
        if (r == 0) {
          ssize_t w = write_at(f, buf, n, (off_t)position);
          r = w < 0 ? (int)w : (size_t)w < n ? -ENOSPC : 0;
        }
        if (hfs_close(f) == -1 && r == 0) r = err();
      }
    }
  }
  UNLOCK();
  return r;
}

int hfsfs_removexattr(hfsfs *fs, const char *path, const char *name) {
  MACPATH(mp, path);
  if (strcmp(name, VF_XATTR_FINDERINFO) != 0 && strcmp(name, VF_XATTR_RESOURCEFORK) != 0) return -ENOTSUP;
  if (fs->readonly) return -EROFS;
  int r;
  LOCK();
  if (strcmp(name, VF_XATTR_FINDERINFO) == 0) {
    unsigned char fi[32];
    if ((r = vf_finfo_get(fs->vol, mp, fi)) == 0) {
      if (is_zero(fi, 32)) r = -ENOATTR;
      else { memset(fi, 0, 32); r = vf_finfo_set(fs->vol, mp, fi); }
    }
  } else {
    long len = rsrc_len(fs, mp);
    if (len < 0) r = (int)len;
    else if (len == 0) r = -ENOATTR;
    else {
      hfsfile *f = open_fork(fs, mp, 1, &r);
      if (f) {
        r = set_length(f, 0);
        if (hfs_close(f) == -1 && r == 0) r = err();
      }
    }
  }
  UNLOCK();
  return r;
}

ssize_t hfsfs_listxattr(hfsfs *fs, const char *path, char *buf, size_t n) {
  MACPATH(mp, path);
  unsigned char fi[32];
  LOCK();
  int r = vf_finfo_get(fs->vol, mp, fi);
  long len = r < 0 ? r : rsrc_len(fs, mp);
  UNLOCK();
  if (r < 0) return r;
  if (len < 0) return len;
  size_t need = 0;
  const char *names[2]; int k = 0;
  if (!is_zero(fi, 32)) names[k++] = VF_XATTR_FINDERINFO;
  if (len > 0) names[k++] = VF_XATTR_RESOURCEFORK;
  for (int i = 0; i < k; i++) need += strlen(names[i]) + 1;
  if (!buf || n == 0) return (ssize_t)need;
  if (n < need) return -ERANGE;
  size_t o = 0;
  for (int i = 0; i < k; i++) { size_t l = strlen(names[i]) + 1; memcpy(buf + o, names[i], l); o += l; }
  return (ssize_t)need;
}

int hfsfs_statfs(hfsfs *fs, struct statvfs *sv) {
  hfsvolent v;
  LOCK(); errno = 0;
  int r = hfs_vstat(fs->vol, &v) == -1 ? err() : 0;
  UNLOCK();
  if (r < 0) return r;
  memset(sv, 0, sizeof *sv);
  sv->f_bsize = sv->f_frsize = v.alblocksz;
  sv->f_blocks = v.totbytes / v.alblocksz;
  sv->f_bfree = sv->f_bavail = v.freebytes / v.alblocksz;
  sv->f_files = v.numfiles + v.numdirs + sv->f_bfree;
  sv->f_ffree = sv->f_favail = sv->f_bfree;
  /* platform: 31 MacRoman characters can take up to 155 bytes as UTF-8 NFD; longer names are refused one by one */
  sv->f_namemax = 255;
  if (fs->readonly) sv->f_flag |= ST_RDONLY;
  return 0;
}

int hfsfs_utimens(hfsfs *fs, const char *path, const struct timespec tv[2]) {
  MACPATH(mp, path);
  if (fs->readonly) return -EROFS;
  if (tv && is_omit(tv[1].tv_nsec)) return 0;
  hfsdirent e;
  LOCK(); errno = 0;
  int r = hfs_stat(fs->vol, mp, &e) == -1 ? err() : 0;
  if (r == 0) {
    e.mddate = (!tv || is_now(tv[1].tv_nsec)) ? time(NULL) : tv[1].tv_sec;
    if (hfs_setattr(fs->vol, mp, &e) == -1) r = err();
  }
  UNLOCK();
  return r;
}

int hfsfs_volname(hfsfs *fs, char *out, size_t n) {
  hfsvolent v;
  LOCK(); errno = 0;
  int r = hfs_vstat(fs->vol, &v) == -1 ? err() : 0;
  UNLOCK();
  if (r < 0) return r;
  r = vf_name_to_utf8((const unsigned char *)v.name, strlen(v.name), out, n);
  return r < 0 ? r : 0;
}
