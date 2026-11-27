/* platform: host-agnostic -- classic HFS names (names.h): MacRoman bytes on disk, UTF-8 NFD to userland */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdint.h>
#include "names.h"
#include "macroman.inc"

static size_t put_utf8(uint32_t c, char *o) {
  if (c < 0x80) { o[0] = (char)c; return 1; }
  if (c < 0x800) { o[0] = (char)(0xc0 | c >> 6); o[1] = (char)(0x80 | (c & 0x3f)); return 2; }
  o[0] = (char)(0xe0 | c >> 12); o[1] = (char)(0x80 | ((c >> 6) & 0x3f)); o[2] = (char)(0x80 | (c & 0x3f)); return 3;
}

int vf_name_to_utf8(const unsigned char *mac, size_t maclen, char *out, size_t outsize) {
  size_t o = 0;
  for (size_t i = 0; i < maclen; i++) {
    unsigned char b = mac[i];
    uint32_t c[2] = { b, 0 };
    if (b == '/') c[0] = ':';  /* spec: vfs_utfconv.c utf8_encodestr altslash: on-disk '/' shows as ':' */
    else if (b >= 0x80) { c[0] = vf_roman_base[b - 0x80]; c[1] = vf_roman_comb[b - 0x80]; }
    for (int k = 0; k < 2 && c[k]; k++) {
      char tmp[3]; size_t n = put_utf8(c[k], tmp);
      if (o + n + 1 > outsize) return -ENAMETOOLONG;
      for (size_t j = 0; j < n; j++) out[o++] = tmp[j];
    }
  }
  if (o + 1 > outsize) return -ENAMETOOLONG;
  out[o] = 0;
  return (int)o;
}

/* the next code point of strict UTF-8 at *p, advancing *p; 0 at the end, -1 if malformed */
static int32_t next_cp(const unsigned char **p) {
  const unsigned char *s = *p;
  uint32_t c = s[0], min;
  int n;
  if (c == 0) return 0;
  if (c < 0x80) { *p = s + 1; return (int32_t)c; }
  if ((c & 0xe0) == 0xc0) { n = 1; c &= 0x1f; min = 0x80; }
  else if ((c & 0xf0) == 0xe0) { n = 2; c &= 0x0f; min = 0x800; }
  else if ((c & 0xf8) == 0xf0) { n = 3; c &= 0x07; min = 0x10000; }
  else return -1;
  for (int i = 1; i <= n; i++) {
    if ((s[i] & 0xc0) != 0x80) return -1;
    c = c << 6 | (s[i] & 0x3f);
  }
  if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return -1;
  *p = s + n + 1;
  return (int32_t)c;
}

/* the MacRoman byte for BASE followed by COMB (0: BASE alone), or -1 */
static int roman_byte(int32_t base, int32_t comb) {
  for (int i = 0; i < 128; i++) {
    if (comb == 0 ? vf_roman[i] == base
                  : (vf_roman_base[i] == base && vf_roman_comb[i] == comb) ||
                    (vf_roman_alt_base[i] == base && vf_roman_alt_comb[i] == comb))
      return 0x80 + i;
  }
  return -1;
}

int vf_name_from_utf8(const char *utf8, unsigned char *mac, size_t *maclen) {
  const unsigned char *p = (const unsigned char *)utf8;
  size_t n = 0;
  int32_t c = next_cp(&p);
  if (c == 0) return -EINVAL;
  while (c != 0) {
    if (c < 0) return -EINVAL;
    const unsigned char *q = p;
    int32_t d = next_cp(&q);
    int b = -1;
    if (d > 0) b = roman_byte(c, d);  /* a base and its combining mark, as NFD gives them */
    if (b >= 0) p = q;
    else if (c == ':') b = '/';       /* spec: vfs_utfconv.c utf8_decodestr altslash: ':' is stored as '/' */
    else if (c == '/') return -EINVAL;
    else if (c < 0x80) b = c;
    else b = roman_byte(c, 0);
    if (b < 0) return -EINVAL;
    if (n == VF_NAME_MAX) return -ENAMETOOLONG;
    mac[n++] = (unsigned char)b;
    c = next_cp(&p);
  }
  *maclen = n;
  return 0;
}
