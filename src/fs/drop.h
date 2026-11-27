/* platform: macOS-only -- giving up root for the role user, _vintagefs, for good */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_DROP_H
#define VF_DROP_H
#include <sys/types.h>

#define VF_ROLE_USER "_vintagefs"

/* the role user's name (VF_ROLE_USER; in test builds VF_FS_TEST_USER may name another) and IDs: 0, or -1 if absent */
int vf_role_user(const char **name, uid_t *uid, gid_t *gid);
/* becomes NAME (UID, GID) with no way back: supplementary groups, gid, uid, checked, and setuid(0) must then fail.
 * 0, or -1. Test builds (-DVF_FS_TEST_DROP) print "drop to NAME uid U gid G" instead. */
int vf_drop_to(const char *name, uid_t uid, gid_t gid);
#endif
