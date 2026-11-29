/* platform: macOS-only -- fuse_ops.h: hfsfs behind Mavergreen macFUSE's libfuse 3, with its Darwin extensions (birth
 *           times, and the position argument macOS gives resource fork xattrs) */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <syslog.h>
#include <unistd.h>
#include <fuse.h>
#include "hfs/hfsfs.h"
#include "hfs/probe.h"
#include "hfs/devopen.h"
#include "trust.h"
#include "fuse_ops.h"
#include "ready.h"

/* platform: Mavergreen macFUSE's libfuse 3, the framework it loads and the helper it runs, at the paths it names */
#define LIBFUSE "/usr/local/lib/libfuse3.4.dylib"
#define MFMOUNT "/Library/Filesystems/macfuse.fs/Contents/Frameworks/MFMount.framework/Versions/A/MFMount"
#define MOUNT_MACFUSE "/Library/Filesystems/macfuse.fs/Contents/Resources/mount_macfuse"

static int (*p_main)(int, char **, const struct fuse_operations *, size_t, struct libfuse_version *, void *);
static void (*p_exit)(struct fuse *);
static struct fuse_context *(*p_context)(void);

static hfsfs *g_fs;
static int g_served;
static int g_ready = -1;
static int (*g_drop)(void);
static const char *g_device;  /* set when root mounts: the volume is opened after the drop */
static int g_readonly;

/* platform: HFS keeps no owners, and DiskArbitration mounts it noowners: like 10.9's own HFS driver then, every
 *           file belongs to whoever asks (a mount by root serves everyone, as _vintagefs) */
static void to_attr(const struct stat *st, struct fuse_darwin_attr *a) {
  struct fuse_context *c = p_context();
  memset(a, 0, sizeof *a);
  a->ino = st->st_ino; a->mode = st->st_mode; a->nlink = st->st_nlink;
  a->uid = c ? c->uid : st->st_uid; a->gid = c ? c->gid : st->st_gid;
  a->size = st->st_size; a->blocks = st->st_blocks; a->blksize = st->st_blksize;
  a->atimespec = st->st_atimespec; a->mtimespec = st->st_mtimespec; a->ctimespec = st->st_ctimespec;
  a->btimespec = st->st_birthtimespec;
}

static int op_getattr(const char *path, struct fuse_darwin_attr *a, struct fuse_file_info *fi) {
  (void)fi;
  struct stat st;
  int r = hfsfs_getattr(g_fs, path, &st);
  if (r == 0) to_attr(&st, a);
  return r;
}

struct dirctx { void *buf; fuse_darwin_fill_dir_t filler; };
static int fill_one(void *ctx, const char *name, const struct stat *st) {
  struct dirctx *d = ctx; struct fuse_darwin_attr a;
  to_attr(st, &a);
  return d->filler(d->buf, name, &a, 0, 0);
}

static int op_readdir(const char *path, void *buf, fuse_darwin_fill_dir_t filler, off_t off, struct fuse_file_info *fi,
                      enum fuse_readdir_flags flags) {
  (void)off; (void)fi; (void)flags;
  struct dirctx d = { buf, filler };
  filler(buf, ".", NULL, 0, 0);
  filler(buf, "..", NULL, 0, 0);
  return hfsfs_readdir(g_fs, path, fill_one, &d);
}

static int op_mkdir(const char *path, mode_t mode) { (void)mode; return hfsfs_mkdir(g_fs, path); }
static int op_unlink(const char *path) { return hfsfs_unlink(g_fs, path); }
static int op_rmdir(const char *path) { return hfsfs_rmdir(g_fs, path); }

static int op_rename(const char *from, const char *to, unsigned int flags) {
  if (flags & RENAME_SWAP) return -ENOTSUP;
  if (flags & RENAME_EXCL) {
    struct stat st;
    if (hfsfs_getattr(g_fs, to, &st) == 0) return -EEXIST;
  }
  return hfsfs_rename(g_fs, from, to);
}

/* HFS keeps no owners, modes or BSD flags: accepted and ignored, as noowners mounts do, so copies don't fail on them */
static int op_chmod(const char *path, mode_t mode, struct fuse_file_info *fi) { (void)path; (void)mode; (void)fi; return 0; }
static int op_chown(const char *path, uid_t u, gid_t g, struct fuse_file_info *fi) { (void)path; (void)u; (void)g; (void)fi; return 0; }
static int op_chflags(const char *path, struct fuse_file_info *fi, unsigned int flags) { (void)path; (void)fi; (void)flags; return 0; }

static int op_truncate(const char *path, off_t size, struct fuse_file_info *fi) { (void)fi; return hfsfs_truncate(g_fs, path, size); }

static int op_open(const char *path, struct fuse_file_info *fi) {
  uint64_t fh;
  int r = hfsfs_openfile(g_fs, path, (fi->flags & O_ACCMODE) != O_RDONLY, &fh);
  if (r == 0) fi->fh = fh;
  return r;
}

static int op_create(const char *path, mode_t mode, struct fuse_file_info *fi) {
  (void)mode;
  uint64_t fh;
  int r = hfsfs_create(g_fs, path, &fh);
  if (r == 0) fi->fh = fh;
  return r;
}

static int op_read(const char *path, char *buf, size_t n, off_t off, struct fuse_file_info *fi) {
  (void)path;
  return (int)hfsfs_read(g_fs, fi->fh, buf, n, off);
}

static int op_write(const char *path, const char *buf, size_t n, off_t off, struct fuse_file_info *fi) {
  (void)path;
  return (int)hfsfs_write(g_fs, fi->fh, buf, n, off);
}

static int op_release(const char *path, struct fuse_file_info *fi) { (void)path; return hfsfs_release(g_fs, fi->fh); }
static int op_fsync(const char *path, int datasync, struct fuse_file_info *fi) { (void)path; (void)datasync; (void)fi; return hfsfs_sync(g_fs); }

static int op_statfs(const char *path, struct statfs *sf) {
  (void)path;
  struct statvfs sv;
  int r = hfsfs_statfs(g_fs, &sv);
  if (r < 0) return r;
  memset(sf, 0, sizeof *sf);
  sf->f_bsize = (uint32_t)sv.f_bsize; sf->f_iosize = (int32_t)sv.f_bsize;
  sf->f_blocks = sv.f_blocks; sf->f_bfree = sv.f_bfree; sf->f_bavail = sv.f_bavail;
  sf->f_files = sv.f_files; sf->f_ffree = sv.f_ffree;
  return 0;
}

static int op_setxattr(const char *path, const char *name, const char *val, size_t n, int flags, uint32_t position) {
  return hfsfs_setxattr(g_fs, path, name, val, n, flags, position);
}
static int op_getxattr(const char *path, const char *name, char *buf, size_t n, uint32_t position) {
  return (int)hfsfs_getxattr(g_fs, path, name, buf, n, position);
}
static int op_listxattr(const char *path, char *buf, size_t n) { return (int)hfsfs_listxattr(g_fs, path, buf, n); }
static int op_removexattr(const char *path, const char *name) { return hfsfs_removexattr(g_fs, path, name); }

static int op_utimens(const char *path, const struct timespec tv[3], struct fuse_file_info *fi) {
  (void)fi;
  return hfsfs_utimens(g_fs, path, tv);
}

static void *op_init(struct fuse_conn_info *conn, struct fuse_config *cfg) {
  (void)conn;
  cfg->use_ino = 1;  /* HFS catalog node IDs are stable inode numbers */
  g_served = 1;
  /* spec: 2026-11-27-vintagefs-hfs plan Task 5 -- root mounts, then serves as _vintagefs: the device and the volume are
   *       open already, and no request has been answered yet */
  if (g_drop && g_drop() != 0) { close(g_ready); g_ready = -1; p_exit(p_context()->fuse); return NULL; }
  /* spec: 2026-11-27-vintagefs-design.md -- root reads nothing past the MDB: libhfs parses the volume only now */
  if (g_device) {
    int r = hfsfs_open(g_device, g_readonly, &g_fs);
    if (r < 0) {
      syslog(LOG_ERR, "%s: %s; unmounting", g_device, strerror(-r));
      close(g_ready); g_ready = -1;
      p_exit(p_context()->fuse);
      return NULL;
    }
  }
  vf_ready_say(g_ready); g_ready = -1;
  return NULL;
}

static void op_destroy(void *data) {
  (void)data;
  if (!g_fs) return;
  hfsfs_close(g_fs);  /* sets the clean bit last */
  syslog(LOG_NOTICE, "unmounted: volume closed");
  g_fs = NULL;
}

static const struct fuse_operations ops = {
  .getattr = op_getattr, .readdir = op_readdir, .mkdir = op_mkdir, .unlink = op_unlink, .rmdir = op_rmdir,
  .rename = op_rename, .chmod = op_chmod, .chown = op_chown, .truncate = op_truncate, .open = op_open,
  .read = op_read, .write = op_write, .statfs = op_statfs, .release = op_release, .setxattr = op_setxattr,
  .getxattr = op_getxattr, .listxattr = op_listxattr, .removexattr = op_removexattr, .init = op_init,
  .destroy = op_destroy, .create = op_create, .utimens = op_utimens, .chflags = op_chflags, .fsync = op_fsync,
};

/* libfuse, loaded only by the mount (DiskArbitration runs the probe and the checker as root too, and they need none of
 * it). Root loads it only when it, MFMount and mount_macfuse are root's alone: /usr/local is often a user's (Homebrew),
 * and a library there would run as root. 0, or -1 having said why. */
static int load_libfuse(void) {
  char lib[PATH_MAX], other[PATH_MAX];
  const char *path = LIBFUSE;
  if (geteuid() == 0) {
    const char *bad = vf_path_trusted(LIBFUSE, lib, sizeof lib) ? LIBFUSE
                      : vf_path_trusted(MFMOUNT, other, sizeof other) ? MFMOUNT
                      : vf_path_trusted(MOUNT_MACFUSE, other, sizeof other) ? MOUNT_MACFUSE : NULL;
    if (bad) {
      fprintf(stderr, "vintagefs: %s is missing or a user can change it: root will not load it\n", bad);
      syslog(LOG_ERR, "%s is missing or a user can change it: root will not load it", bad);
      return -1;
    }
    path = lib;
  }
  void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (h) {
    p_main = (int (*)(int, char **, const struct fuse_operations *, size_t, struct libfuse_version *, void *))dlsym(h, "fuse_main_real_versioned");
    p_exit = (void (*)(struct fuse *))dlsym(h, "fuse_exit");
    p_context = (struct fuse_context *(*)(void))dlsym(h, "fuse_get_context");
  }
  if (!p_main || !p_exit || !p_context) {
    fprintf(stderr, "vintagefs: cannot load macFUSE's %s: %s\n", LIBFUSE, h ? "symbols missing" : dlerror());
    syslog(LOG_ERR, "cannot load %s: %s", LIBFUSE, h ? "symbols missing" : dlerror());
    return -1;
  }
  return 0;
}

/* SRC with fuse_opt's separators (',' and '\') escaped, into OUT */
static void opt_escape(const char *src, char *out, size_t n) {
  size_t o = 0;
  for (; *src && o + 3 < n; src++) {
    if (*src == ',' || *src == '\\') out[o++] = '\\';
    out[o++] = *src;
  }
  out[o] = 0;
}

int vf_fuse_main(const struct vf_mount *m) {
  const char *device = m->device;
  int readonly = m->readonly;
  g_drop = m->drop;
  g_ready = m->ready_fd;
  if (load_libfuse() != 0) return 1;
  char vn[160], evn[330], ebsd[80], opts[600];
  int r;
  if (m->drop) {
    /* root: only the MDB now (the name, and whether it was unmounted cleanly); the rest after the drop, in op_init */
    int fd = vf_open_device(device, O_RDONLY), clean = 0;
    r = fd < 0 ? -errno : vf_hfs_clean(fd, &clean);
    if (r == 0 && vf_probe(fd, 1, vn, sizeof vn) != 1) snprintf(vn, sizeof vn, "untitled");
    if (fd >= 0) close(fd);
    if (r == 0 && !clean) readonly = 1;  /* as below */
    g_device = device; g_readonly = readonly;
  } else {
    r = hfsfs_open(device, readonly, &g_fs);
    if (r == -EROFS && !readonly) {
      /* not unmounted cleanly: read-only until it is repaired, as 10.9 does for HFS+ (spec: 2026-11-27-vintagefs-design.md goal 2) */
      readonly = 1;
      r = hfsfs_open(device, 1, &g_fs);
    }
    if (r == 0 && hfsfs_volname(g_fs, vn, sizeof vn) < 0) snprintf(vn, sizeof vn, "untitled");
  }
  if (r < 0) {
    fprintf(stderr, "vintagefs: %s: %s\n", device, strerror(-r));
    syslog(LOG_ERR, "%s (%s): %s", m->bsdname, device, strerror(-r));
    return 1;
  }
  opt_escape(vn, evn, sizeof evn); opt_escape(m->bsdname, ebsd, sizeof ebsd);
  /* platform: fsname is the mount's source, and DiskArbitration ties a mount to its disk by it, again after every
   *           unmount anywhere (VM run 2026-11-28): "vintagefs_hfs@diskN" (linuxfs's form) lost the tie, so eject said
   *           "unmounted", left the volume mounted and the disk busy; /dev/diskN keeps it.
   *           noappledouble keeps ._ files off the volume, since Finder info and resource forks are served natively;
   *           nonorm_insensitive leaves names as hfsfs maps them (macFUSE 5.5.0-mavericks.5 and later);
   *           a mount for everyone defers permissions to hfsfs, which gives each file to whoever asks: macFUSE would
   *           otherwise check them against the owner it cached for whoever asked first (root, at mount) */
  snprintf(opts, sizeof opts, "local,noappledouble,nonorm_insensitive,volname=%s,fsname=/dev/%s%s%s", evn, ebsd,
           readonly ? ",rdonly" : "", m->allow_other ? ",allow_other,defer_permissions" : "");
  char *argv[] = { "mount_vintagefs_hfs", "-f", "-o", opts, (char *)m->mountpoint, NULL };
  /* platform: fuse_main is an inline wrapper around this, filling in the version the headers were built for */
  struct libfuse_version version = { .major = FUSE_MAJOR_VERSION, .minor = FUSE_MINOR_VERSION, .hotfix = FUSE_HOTFIX_VERSION,
                                     .darwin_extensions_enabled = FUSE_DARWIN_ENABLE_EXTENSIONS, .padding = 0 };
  r = p_main(5, argv, &ops, sizeof ops, &version, NULL);
  if (!g_served && g_fs) { hfsfs_close(g_fs); g_fs = NULL; }
  return r;
}
