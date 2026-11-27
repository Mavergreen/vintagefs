/* platform: macOS-only -- drop.h, as linuxfs's tools/fs.c drops to _linuxfs */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "drop.h"

int vf_role_user(const char **name, uid_t *uid, gid_t *gid) {
  const char *n = VF_ROLE_USER;
#ifdef VF_FS_TEST_DROP
  const char *t = getenv("VF_FS_TEST_USER");
  if (t && *t) n = t;
#endif
  struct passwd *pw = getpwnam(n);
  if (!pw) return -1;
  *name = n; *uid = pw->pw_uid; *gid = pw->pw_gid;
  return 0;
}

int vf_drop_to(const char *name, uid_t uid, gid_t gid) {
#ifdef VF_FS_TEST_DROP
  printf("drop to %s uid %d gid %d\n", name, (int)uid, (int)gid);
  return 0;
#else
  if (initgroups(name, (int)gid) != 0 || setgid(gid) != 0 || setuid(uid) != 0) return -1;
  if (getuid() != uid || geteuid() != uid || getgid() != gid || getegid() != gid) return -1;
  return setuid(0) == -1 ? 0 : -1;
#endif
}
