/* platform: host-agnostic -- the bundle's checker: hfsutils' hfsck on the MDB, then verify.h on the structure; reporting only */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_CHECK_H_
#define VF_CHECK_H_

/* checks the classic HFS volume at DEVICE, read-only, printing hfsck's report on stdout: 0 with the problems found in
 * *PROBLEMS (nothing is repaired), or a negative errno if it could not be read */
int vf_check(const char *device, int *problems);
#endif
