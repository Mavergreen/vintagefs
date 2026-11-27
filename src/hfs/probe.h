/* platform: host-agnostic -- the DiskArbitration bundle's probe: which volumes it claims, and the identity it gives them */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_PROBE_H
#define VF_PROBE_H
#include <stddef.h>

/* reads the volume on FD: 1 if the bundle claims it (classic HFS, not a wrapper around HFS+, on WRITABLE media), with
 * its name as UTF-8 in NAME (N bytes; 156 always suffice); 0 if not; a negative errno if FD cannot be read */
int vf_probe(int fd, int writable, char *name, size_t n);
/* the volume's identity as an uppercase UUID string (36 characters and a NUL) in OUT: 0, or -EINVAL if FD holds no
 * classic HFS volume, or a negative errno */
int vf_probe_uuid(int fd, char out[37]);
#endif
