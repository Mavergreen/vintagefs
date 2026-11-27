/* platform: host-agnostic -- classic HFS names: MacRoman bytes on disk (up to 31), UTF-8 NFD to userland, mapped as
 *           10.9's own HFS driver maps them, so a volume's names don't change between its two drivers
 * spec: xnu-2422.115.4 bsd/hfs/hfs_encodings.c (mac_roman_to_unicode), bsd/vfs/vfs_utfconv.c (altslash ':') */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_NAMES_H
#define VF_NAMES_H
#include <stddef.h>

#define VF_NAME_MAX 31

/* MAC (MACLEN bytes) as NUL-terminated UTF-8 NFD in OUT, '/' shown as ':'; the length, or -ENAMETOOLONG if
 * OUTSIZE is too small (156 always suffices) */
int vf_name_to_utf8(const unsigned char *mac, size_t maclen, char *out, size_t outsize);

/* UTF8 (NFC or NFD) as MacRoman in MAC (VF_NAME_MAX bytes), ':' stored as '/'; 0, -ENAMETOOLONG (over
 * VF_NAME_MAX bytes) or -EINVAL (empty, malformed UTF-8, a '/', or a character MacRoman lacks) */
int vf_name_from_utf8(const char *utf8, unsigned char *mac, size_t *maclen);
#endif
