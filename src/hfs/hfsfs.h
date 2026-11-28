/* platform: host-agnostic -- hfsfs: one classic HFS volume (through libhfs) served by UTF-8 path, the way a FUSE
 *           filesystem is asked: forks, Finder info and the "unmounted cleanly" bit. Every call returns 0 (or a count)
 *           or a negative errno, and is safe from any thread. */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_HFSFS_H
#define VF_HFSFS_H
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <time.h>
#include "hfsapi.h"

typedef struct hfsfs hfsfs;

#define VF_XATTR_FINDERINFO "com.apple.FinderInfo"
#define VF_XATTR_RESOURCEFORK "com.apple.ResourceFork"

/* mounts DEVICE (a path; /dev/fd/N works). Read-write: -EROFS if the volume's clean bit is clear (it was not
 * unmounted cleanly), else the bit is cleared on disk before this returns. */
int hfsfs_open(const char *device, int readonly, hfsfs **out);
/* flushes and unmounts; read-write, it sets the clean bit as the last write */
void hfsfs_close(hfsfs *);
/* puts every change on the disk, the volume still marked in use: fsync(2) and FUSE's flush */
int hfsfs_sync(hfsfs *);

int hfsfs_getattr(hfsfs *, const char *path, struct stat *);
/* calls FILL once per entry (not "." or ".."), stopping early if FILL returns non-zero */
int hfsfs_readdir(hfsfs *, const char *path, int (*fill)(void *ctx, const char *name, const struct stat *), void *ctx);
int hfsfs_mkdir(hfsfs *, const char *path);
int hfsfs_rmdir(hfsfs *, const char *path);
int hfsfs_unlink(hfsfs *, const char *path);
/* POSIX rename: replaces a file by a file, or an empty folder by a folder */
int hfsfs_rename(hfsfs *, const char *from, const char *to);

/* file handles name an open data fork */
int hfsfs_create(hfsfs *, const char *path, uint64_t *fh);
int hfsfs_openfile(hfsfs *, const char *path, int writable, uint64_t *fh);
int hfsfs_release(hfsfs *, uint64_t fh);
ssize_t hfsfs_read(hfsfs *, uint64_t fh, void *buf, size_t n, off_t off);
/* a write past the end fills the gap with zeros; one that runs out of space returns what it wrote, then -ENOSPC */
ssize_t hfsfs_write(hfsfs *, uint64_t fh, const void *buf, size_t n, off_t off);
int hfsfs_truncate(hfsfs *, const char *path, off_t size);

/* com.apple.FinderInfo (32 bytes: FInfo or DInfo, then FXInfo or DXInfo, big-endian as on disk; absent when all zero)
 * and com.apple.ResourceFork (the resource fork; absent when empty; POSITION is an offset into it). Any other name
 * is -ENOTSUP. A NULL BUF with N 0 asks for the size. */
ssize_t hfsfs_getxattr(hfsfs *, const char *path, const char *name, void *buf, size_t n, uint32_t position);
int hfsfs_setxattr(hfsfs *, const char *path, const char *name, const void *buf, size_t n, int flags, uint32_t position);
int hfsfs_removexattr(hfsfs *, const char *path, const char *name);
ssize_t hfsfs_listxattr(hfsfs *, const char *path, char *buf, size_t n);

int hfsfs_statfs(hfsfs *, struct statvfs *);
/* sets the modification time (TV[1]); access times are not kept by HFS */
int hfsfs_utimens(hfsfs *, const char *path, const struct timespec tv[2]);
int hfsfs_volname(hfsfs *, char *out, size_t n);

/* reads only the MDB of the volume open on FD: 0 with *CLEAN set, -EINVAL if it is not classic HFS, or -errno */
int vf_hfs_clean(int fd, int *clean);
#endif
