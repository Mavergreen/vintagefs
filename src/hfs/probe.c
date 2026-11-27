/* platform: host-agnostic -- probe.h: classic HFS's master directory block, read straight from the device */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "names.h"
#include "probe.h"

/* spec: Inside Macintosh: Files 2-60 -- the MDB, 162 bytes at byte 1024: drSigWord "BD" at 0, drCrDate at 2,
 *       drAlBlkSiz at 20, drVN (a Pascal string of up to 27 bytes) at 36, drEmbedSigWord at 124 ("H+" for a wrapper) */
#define MDB 1024
#define MDB_LEN 162

/* the MDB into M: 1 if it is classic HFS's, 0 if not, or a negative errno */
static int read_mdb(int fd, unsigned char m[MDB_LEN]) {
  /* platform: a raw device reads whole sectors only, and some are 4096 bytes: one aligned read from the start */
  unsigned char b[4096];
  ssize_t got = pread(fd, b, sizeof b, 0);
  if (got < 0) return -errno;
  if (got < MDB + MDB_LEN) return 0;
  memcpy(m, b + MDB, MDB_LEN);
  uint32_t alblk = (uint32_t)m[20] << 24 | (uint32_t)m[21] << 16 | (uint32_t)m[22] << 8 | m[23];
  return m[0] == 'B' && m[1] == 'D' && alblk && alblk % 512 == 0 && !(m[124] == 'H' && m[125] == '+');
}

int vf_probe(int fd, int writable, char *name, size_t n) {
  unsigned char m[MDB_LEN];
  int r = read_mdb(fd, m);
  if (r <= 0) return r;
  /* spec: 2026-11-27-vintagefs-design.md -- read-only media stay with 10.9's own HFS driver, which reads classic HFS */
  if (!writable) return 0;
  size_t len = m[36] > 27 ? 27 : m[36];
  return vf_name_to_utf8(m + 37, len, name, n) < 0 ? 0 : 1;
}

/* spec: DETAILS.md "A classic HFS volume's identity" -- a version 8 UUID: the 128-bit FNV-1a hash of "vintagefs-hfs",
 *       drCrDate's 4 bytes and drVN (its length byte and its bytes), with RFC 9562's version and variant bits set */
int vf_probe_uuid(int fd, char out[37]) {
  unsigned char m[MDB_LEN];
  int r = read_mdb(fd, m);
  if (r <= 0) return r < 0 ? r : -EINVAL;
  unsigned char in[13 + 4 + 28];
  size_t len = m[36] > 27 ? 27 : m[36], k = 0;
  memcpy(in, "vintagefs-hfs", 13); k = 13;
  memcpy(in + k, m + 2, 4); k += 4;
  in[k++] = (unsigned char)len;
  memcpy(in + k, m + 37, len); k += len;
  /* spec: draft-eastlake-fnv -- FNV-1a, 128 bits: offset basis 6c62272e07bb014262b821756295c58d, prime 2^88 + 0x13b */
  unsigned __int128 h = ((unsigned __int128)0x6c62272e07bb0142ULL << 64) | 0x62b821756295c58dULL;
  const unsigned __int128 p = ((unsigned __int128)1 << 88) | 0x13b;
  for (size_t i = 0; i < k; i++) { h ^= in[i]; h *= p; }
  unsigned char u[16];
  for (int i = 15; i >= 0; i--) { u[i] = (unsigned char)h; h >>= 8; }
  u[6] = (unsigned char)((u[6] & 0x0f) | 0x80);
  u[8] = (unsigned char)((u[8] & 0x3f) | 0x80);
  snprintf(out, 37, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", u[0], u[1], u[2], u[3], u[4],
           u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
  return 0;
}
