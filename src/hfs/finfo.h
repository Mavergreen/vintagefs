/* platform: host-agnostic -- the parts of a classic HFS volume libhfs's public API leaves out, for hfsfs: a catalog
 *           entry's whole Finder info, and marking the volume in use */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_FINFO_H
#define VF_FINFO_H
#include "hfsapi.h"

/* the 32 bytes of com.apple.FinderInfo for the entry at MACPATH (a libhfs path): FInfo and FXInfo for a file, DInfo
 * and DXInfo for a folder, big-endian as on disk; 0 or -errno */
int vf_finfo_get(hfsvol *vol, const char *macpath, unsigned char out[32]);
/* sets them, in the catalog and in every open handle on the file; 0 or -errno */
int vf_finfo_set(hfsvol *vol, const char *macpath, const unsigned char in[32]);
/* clears the volume's "unmounted cleanly" bit on disk now, rather than at libhfs's first write; 0 or -errno */
int vf_mark_in_use(hfsvol *vol);
#endif
