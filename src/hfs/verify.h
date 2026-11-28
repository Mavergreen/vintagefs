/* platform: host-agnostic -- a read-only structural check of a classic HFS volume, from its bytes: both B-trees, every
 *           extent against the allocation bitmap, and the catalog's threads, parents and counts against the MDB */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_VERIFY_H_
#define VF_VERIFY_H_

/* checks the volume on FD (the MDB at byte 1024), calling SAY once per problem with a sentence: the number of problems,
 * or a negative errno if FD could not be read */
int vf_verify(int fd, void (*say)(void *ctx, const char *problem), void *ctx);
#endif
