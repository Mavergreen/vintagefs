/* platform: macOS-only -- vintagefs-fs: the one program in /System/Library/Filesystems/vintagefs_hfs.fs, copied under
 *           three names, which picks its role from argv[0]. DiskArbitration runs it with a bare environment.
 *
 * vintagefs_hfs.util -p BSD removable|fixed readonly|writable   claimed: the volume name on stdout, exit 255; else 254
 *                                                               (the media decides writability, not the last argument)
 * vintagefs_hfs.util -k BSD                                     its UUID on stdout (no newline), exit 253; else 254
 * fsck_vintagefs_hfs -q|-n|-y [-f] [-p] [-d] DEV                -q: 0 clean, 3 not unmounted cleanly; -n, -y: hfsck's
 *                                                               checks, 0 sound, 8 problems (-y repairs nothing yet)
 * mount_vintagefs_hfs [-o OPT[,OPT]...]... DEV MNT              opens DEV (read-only for ro or rdonly) on fd 3 and
 *                                                               serves it through macFUSE, returning once it is mounted;
 *                                                               run by root (nobody logged in), it mounts for every user
 *                                                               and serves as _vintagefs
 * vintagefs-fs [-o ...]... DEV MNT                              the mount, by hand, in the foreground
 *
 * -DVF_FS_TEST_DROP (tests/fs-test.sh only, never shipped) takes the root path when VF_FS_TEST_ROOT is set, prints the
 * drop instead of making it, and serves in the foreground.
 */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/disk.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include "drop.h"
#include "fuse_ops.h"
#include "ready.h"
#include "hfs/check.h"
#include "hfs/hfsfs.h"
#include "hfs/probe.h"

/* spec: sys/loadable_fs.h -- FSUR_RECOGNIZED (-1), FSUR_UNRECOGNIZED (-2), FSUR_IO_SUCCESS (-3), as exit statuses */
#define FSUR_RECOGNIZED 255
#define FSUR_UNRECOGNIZED 254
#define FSUR_IO_SUCCESS 253
/* platform: fsck_hfs -q's status for a volume not unmounted cleanly, which DiskArbitration answers with -y */
#define FSCK_DIRTY 3
#define FSCK_PROBLEMS 8
#define MOUNT_WAIT_S 30

/* "disk3" or "disk3s2", and nothing else */
static int valid_bsd(const char *s) {
  const char *q = s;
  if (strncmp(q, "disk", 4) != 0) return 0;
  q += 4;
  if (!isdigit((unsigned char)*q)) return 0;
  while (isdigit((unsigned char)*q)) q++;
  if (*q == 's') {
    q++;
    if (!isdigit((unsigned char)*q)) return 0;
    while (isdigit((unsigned char)*q)) q++;
  }
  return *q == '\0' && q - s <= 32;
}

/* platform: 10.9's DiskArbitration probes with "removable readonly" whatever the media (seen on the VM, 2026-11-28), so
 *           the probe asks the media itself; a device it cannot ask counts as read-only, for 10.9's own driver */
static int media_writable(int fd) {
  uint32_t w = 0;
  return ioctl(fd, DKIOCISWRITABLE, &w) == 0 && w != 0;
}

static int util(int argc, char **argv) {
  char path[64], name[256], uuid[37];
  int probe = argc == 5 && strcmp(argv[1], "-p") == 0, ident = argc == 3 && strcmp(argv[1], "-k") == 0;
  if ((!probe && !ident) || !valid_bsd(argv[2]) ||
      (probe && ((strcmp(argv[3], "removable") && strcmp(argv[3], "fixed")) ||
                 (strcmp(argv[4], "readonly") && strcmp(argv[4], "writable"))))) {
    syslog(LOG_NOTICE, "util: unknown arguments");
    return FSUR_UNRECOGNIZED;
  }
  snprintf(path, sizeof path, "/dev/r%s", argv[2]);
  int fd = open(path, O_RDONLY);
  if (fd < 0) { syslog(LOG_NOTICE, "%s: cannot open: %s", argv[2], strerror(errno)); return FSUR_UNRECOGNIZED; }
  if (probe) {
    int r = vf_probe(fd, media_writable(fd), name, sizeof name);
    close(fd);
    if (r != 1) return FSUR_UNRECOGNIZED;
    printf("%s\n", name);
    syslog(LOG_NOTICE, "%s: classic HFS claimed", argv[2]);
    return FSUR_RECOGNIZED;
  }
  int r = vf_probe_uuid(fd, uuid);
  close(fd);
  if (r != 0) return FSUR_UNRECOGNIZED;
  /* platform: as hfs.util: no newline, and FSUR_IO_SUCCESS, the status DiskArbitration takes a -k answer on */
  printf("%s", uuid);
  return FSUR_IO_SUCCESS;
}

/* run by root: DiskArbitration runs every role as root when nobody is logged in, and the checker always */
static int as_root(void) {
#ifdef VF_FS_TEST_DROP
  return getenv("VF_FS_TEST_ROOT") != NULL;
#else
  return getuid() == 0;
#endif
}

static int fsck(int argc, char **argv) {
  int mode = 0, i;
  for (i = 1; i < argc - 1 && argv[i][0] == '-'; i++)
    for (const char *f = argv[i] + 1; *f; f++) {
      if (strchr("qny", *f)) mode = *f;
      else if (!strchr("fpd", *f)) mode = -1;  /* -f, -p and -d (force, preen, debug) change nothing here */
      if (mode < 0) break;
    }
  if (mode <= 0 || i != argc - 1) {
    fprintf(stderr, "usage: fsck_vintagefs_hfs -q|-n|-y [-f] [-p] [-d] device\n");
    return FSCK_PROBLEMS;
  }
  const char *dev = argv[argc - 1];
  if (mode == 'q') {
    int clean = 0, fd = open(dev, O_RDONLY), r = fd < 0 ? -errno : vf_hfs_clean(fd, &clean);
    if (fd >= 0) close(fd);
    if (r < 0) { syslog(LOG_NOTICE, "fsck -q %s: %s", dev, strerror(-r)); return FSCK_PROBLEMS; }
    syslog(LOG_NOTICE, "fsck -q %s: %s", dev, clean ? "clean" : "not unmounted cleanly");
    return clean ? 0 : FSCK_DIRTY;
  }
  /* spec: 2026-11-27-vintagefs-design.md -- root reads nothing past the MDB: the device is opened as root, and the
   *       volume parsed as the role user */
  int dfd = open(dev, O_RDONLY);
  if (dfd < 0) { printf("%s: cannot check: %s\n", dev, strerror(errno)); return FSCK_PROBLEMS; }
  if (as_root()) {
    const char *user; uid_t uid; gid_t gid;
    if (vf_role_user(&user, &uid, &gid) != 0 || vf_drop_to(user, uid, gid) != 0) {
      printf("%s: cannot check: no user %s to check as; reinstall vintagefs\n", dev, VF_ROLE_USER);
      syslog(LOG_ERR, "fsck -%c %s: could not become %s: refused", mode, dev, VF_ROLE_USER);
      return FSCK_PROBLEMS;
    }
    fflush(stdout);
  }
  char fdpath[32];
  snprintf(fdpath, sizeof fdpath, "/dev/fd/%d", dfd);
  int problems = 0, r = vf_check(fdpath, &problems);
  close(dfd);
  if (r < 0) {
    printf("%s: cannot check: %s\n", dev, strerror(-r));
    syslog(LOG_NOTICE, "fsck -%c %s: %s", mode, dev, strerror(-r));
    return FSCK_PROBLEMS;
  }
  /* spec: 2026-11-27-vintagefs-hfs plan Task 5 -- -y checks and repairs nothing; plan 2b repairs */
  printf("** %s: %d problem%s found%s\n", dev, problems, problems == 1 ? "" : "s", problems && mode == 'y' ? "; none repaired" : "");
  syslog(LOG_NOTICE, "fsck -%c %s: %d problems", mode, dev, problems);
  return problems ? FSCK_PROBLEMS : 0;
}

static const char *g_user;
static uid_t g_uid;
static gid_t g_gid;
static int drop(void) {
  int r = vf_drop_to(g_user, g_uid, g_gid);
  if (r) syslog(LOG_ERR, "mount: could not become %s; unmounting", g_user);
  return r;
}

/* until MNT holds this disk's mount (fsname /dev/BSD) or the server exits: 0 mounted, else non-zero */
/* platform: once the server says it serves, the mount is there to be seen; DiskArbitration looks for it as soon as
 *           this exits */
static int seen_mounted(const char *mnt, const char *bsd) {
  char want[80]; struct statfs sf;
  snprintf(want, sizeof want, "/dev/%s", bsd);
  for (int i = 0; i < 50; i++) {
    if (statfs(mnt, &sf) == 0 && strcmp(sf.f_mntfromname, want) == 0) return 1;
    struct timespec t = { 0, 100 * 1000 * 1000 };
    nanosleep(&t, NULL);
  }
  return 0;
}

/* spec: 2026-11-27-vintagefs-design.md -- a server that fails after the mount (root's, after the drop) leaves the kernel's mount
 *       behind, dead; the mount program removes its own: macfuse, from /dev/BSD (MNT_NOWAIT: a dead mount blocks) */
static void drop_dead_mount(const char *bsd) {
  char want[80]; struct statfs *mp; int n = getmntinfo(&mp, MNT_NOWAIT);
  snprintf(want, sizeof want, "/dev/%s", bsd);
  for (int i = 0; i < n; i++)
    if (strcmp(mp[i].f_mntfromname, want) == 0 && strcmp(mp[i].f_fstypename, "macfuse") == 0) {
      int u = unmount(mp[i].f_mntonname, MNT_FORCE);
      syslog(LOG_NOTICE, "mount %s: removed the dead mount on %s%s%s", bsd, mp[i].f_mntonname, u ? ": " : "",
             u ? strerror(errno) : "");
    }
}

static int mount_role(int argc, char **argv, int by_hand) {
  int ro = 0, i = 1;
  signal(SIGCHLD, SIG_DFL);
  for (; i + 1 < argc && strcmp(argv[i], "-o") == 0; i += 2) {
    char opts[512], *save = NULL;
    snprintf(opts, sizeof opts, "%s", argv[i + 1]);
    for (char *o = strtok_r(opts, ",", &save); o; o = strtok_r(NULL, ",", &save))
      if (strcmp(o, "ro") == 0 || strcmp(o, "rdonly") == 0) ro = 1;  /* nodev, noowners, nosuid: always so here */
  }
  const char *dev = i + 2 == argc ? argv[i] : NULL, *mnt = dev ? argv[i + 1] : NULL;
  const char *bsd = dev && strncmp(dev, "/dev/", 5) == 0 ? dev + 5 : "";
  if (*bsd == 'r') bsd++;
  if (!dev || !valid_bsd(bsd)) {
    fprintf(stderr, "usage: mount_vintagefs_hfs [-o options]... /dev/diskN mountpoint\n");
    return 1;
  }
  int fd = ro ? -1 : open(dev, O_RDWR);
  if (fd < 0 && !ro && (errno == EACCES || errno == EPERM || errno == EROFS)) {
    syslog(LOG_NOTICE, "mount %s: not writable (%s): mounting read-only", bsd, strerror(errno));
    ro = 1;
  }
  if (fd < 0) fd = open(dev, O_RDONLY);
  if (fd < 0) { syslog(LOG_NOTICE, "mount %s: cannot open: %s", bsd, strerror(errno)); return 1; }
  if (fd != 3) {
    if (dup2(fd, 3) < 0) return 1;
    close(fd);
  }
  struct vf_mount m = { "/dev/fd/3", mnt, bsd, ro, 0, NULL, -1 };
  int root = as_root();
#ifdef VF_FS_TEST_DROP
  by_hand = 1;
#endif
  if (root) {
    if (vf_role_user(&g_user, &g_uid, &g_gid) != 0) {
      fprintf(stderr, "vintagefs: the user %s is missing; reinstall vintagefs\n", VF_ROLE_USER);
      syslog(LOG_ERR, "mount %s: no user %s to serve as: refused", bsd, VF_ROLE_USER);
      return 1;
    }
    m.allow_other = 1;
    m.drop = drop;
  }
  syslog(LOG_NOTICE, "mount %s on %s%s%s", bsd, mnt, ro ? " read-only" : "", root ? ", by root for everyone" : "");
  if (by_hand) return vf_fuse_main(&m) ? 1 : 0;
  /* platform: DiskArbitration waits for the mount program to exit, then looks for the mount: the server stays behind,
   *           and this returns once the mount is there */
  /* spec: 2026-11-27-vintagefs-design.md -- the server says when it serves (ready.h): asking the kernel instead blocks
   *       on a mount whose server is failing (macFUSE's 60 s timeout), then reports that dead mount as there */
  int ready[2];
  if (vf_ready_pipe(ready) != 0) return 1;
  pid_t server = fork();
  if (server < 0) { close(ready[0]); close(ready[1]); return 1; }
  if (server == 0) {
    close(ready[0]); m.ready_fd = ready[1];
    setsid();
    int null = open("/dev/null", O_RDWR);
    if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); if (null > 3) close(null); }
    _exit(vf_fuse_main(&m) ? 1 : 0);
  }
  close(3); close(ready[1]);
  int r = vf_ready_wait(server, ready[0], MOUNT_WAIT_S);
  if (r) syslog(LOG_NOTICE, "mount %s: its server stopped, or said nothing for %d s", bsd, MOUNT_WAIT_S);
  else if (!seen_mounted(mnt, bsd)) {
    syslog(LOG_NOTICE, "mount %s: its server serves, but the mount is not there; stopping it", bsd);
    kill(server, SIGKILL); waitpid(server, NULL, 0); r = 1;
  }
  if (r) drop_dead_mount(bsd);
  syslog(LOG_NOTICE, "mount %s: %s", bsd, r ? "failed" : "mounted");
  return r;
}

int main(int argc, char **argv) {
  const char *me = argc > 0 ? strrchr(argv[0], '/') : NULL;
  me = me ? me + 1 : argc > 0 ? argv[0] : "";
  openlog("vintagefs", LOG_PID, LOG_DAEMON);
  if (strcmp(me, "vintagefs_hfs.util") == 0) return util(argc, argv);
  if (strcmp(me, "fsck_vintagefs_hfs") == 0) return fsck(argc, argv);
  if (strcmp(me, "mount_vintagefs_hfs") == 0) return mount_role(argc, argv, 0);
  if (strcmp(me, "vintagefs-fs") == 0) return mount_role(argc, argv, 1);
  syslog(LOG_NOTICE, "run as %s, which is no role's name", me);
  return FSUR_UNRECOGNIZED;
}
