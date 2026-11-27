/* platform: host-agnostic -- whether root may load or run a file: the mount tool's check on macFUSE's pieces */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_TRUST_H
#define VF_TRUST_H
#include <stddef.h>

/* resolves PATH (absolute) into OUT (N bytes): 0 if it is a regular file that root, and only root, can change, as can
 * every directory down to it (one writable by group 0, or root's with the sticky bit, counts as root's); -1 if a user
 * can change any of them; -2 if it is missing, relative, not a regular file, or OUT is too small. Open OUT, not PATH. */
int vf_path_trusted(const char *path, char *out, size_t n);
#endif
