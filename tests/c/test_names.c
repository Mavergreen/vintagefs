/* platform: host-agnostic -- classic HFS names: MacRoman on disk, UTF-8 NFD to userland, as 10.9's own HFS driver
 *           shows them (spec: xnu-2422.115.4 bsd/hfs/hfs_encodings.c, bsd/vfs/vfs_utfconv.c) */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <string.h>
#include "check.h"
#include "hfs/names.h"

static int to(const unsigned char *mac, size_t n, char *out) { return vf_name_to_utf8(mac, n, out, 256); }
static int from(const char *u, unsigned char *mac, size_t *n) { return vf_name_from_utf8(u, mac, n); }

static void every_byte_round_trips(void) {
  for (int b = 0x01; b <= 0xff; b++) {
    if (b == ':') continue;  /* never on disk: it is classic Mac OS's path separator */
    unsigned char in[1] = { (unsigned char)b }, back[32]; char u[256]; size_t n = 0;
    int len = to(in, 1, u);
    CHECK(len > 0);
    if (len <= 0) continue;
    CHECK_EQ(strlen(u), (size_t)len);
    CHECK_EQ(from(u, back, &n), 0);
    if (n != 1 || back[0] != b) { fprintf(stderr, "byte 0x%02x came back as %zu byte(s), first 0x%02x\n", b, n, back[0]); check_failures++; }
  }
}

static void apple_table_values(void) {
  char u[256]; unsigned char m[32]; size_t n;
  unsigned char euro[] = { 0xdb }, apple[] = { 0xf0 }, e_acute[] = { 0x8e };
  CHECK_EQ(to(euro, 1, u), 3); CHECK(strcmp(u, "\xe2\x82\xac") == 0);    /* U+20AC */
  CHECK_EQ(to(apple, 1, u), 3); CHECK(strcmp(u, "\xef\xa3\xbf") == 0);   /* U+F8FF */
  CHECK_EQ(to(e_acute, 1, u), 3); CHECK(strcmp(u, "e\xcc\x81") == 0);    /* e U+0301 */
  n = 0; CHECK_EQ(from("\xc3\xa9", m, &n), 0); CHECK_EQ(n, 1); CHECK_EQ(m[0], 0x8e);   /* U+00E9 */
  n = 0; CHECK_EQ(from("e\xcc\x81", m, &n), 0); CHECK_EQ(n, 1); CHECK_EQ(m[0], 0x8e);
  n = 0; CHECK_EQ(from("\xe2\x82\xac", m, &n), 0); CHECK_EQ(n, 1); CHECK_EQ(m[0], 0xdb);
  /* Apple's decomposition leaves U+2000-U+2FFF whole (spec: TN1150 "Unicode Subtleties"), so 0xAD is U+2260, and
     Unicode's own NFD of it (= U+0338) is accepted too */
  unsigned char ne[] = { 0xad };
  CHECK_EQ(to(ne, 1, u), 3); CHECK(strcmp(u, "\xe2\x89\xa0") == 0);
  n = 0; CHECK_EQ(from("=\xcc\xb8", m, &n), 0); CHECK_EQ(n, 1); CHECK_EQ(m[0], 0xad);
}

static void slash_and_colon_swap(void) {
  char u[256]; unsigned char m[32]; size_t n = 0;
  unsigned char disk[] = { 'a', '/', 'b' };
  CHECK_EQ(to(disk, 3, u), 3); CHECK(strcmp(u, "a:b") == 0);
  CHECK_EQ(from("a:b", m, &n), 0); CHECK_EQ(n, 3); CHECK(memcmp(m, disk, 3) == 0);
  CHECK_EQ(from("a/b", m, &n), -EINVAL);  /* a POSIX path separator never names one entry */
}

static void icon_file(void) {
  char u[256]; unsigned char m[32]; size_t n = 0;
  unsigned char disk[] = { 'I', 'c', 'o', 'n', '\r' };
  CHECK_EQ(to(disk, 5, u), 5); CHECK(strcmp(u, "Icon\r") == 0);
  CHECK_EQ(from("Icon\r", m, &n), 0); CHECK_EQ(n, 5); CHECK(memcmp(m, disk, 5) == 0);
}

static void lengths(void) {
  char u[512]; unsigned char m[32]; size_t n = 0;
  for (int i = 0; i < 31; i++) memcpy(u + 3 * i, "e\xcc\x81", 3);   /* 62 NFD codepoints, 93 bytes */
  u[93] = 0;
  CHECK_EQ(from(u, m, &n), 0); CHECK_EQ(n, 31);
  for (int i = 0; i < 31; i++) CHECK_EQ(m[i], 0x8e);
  memcpy(u + 93, "e\xcc\x81", 4);
  CHECK_EQ(from(u, m, &n), -ENAMETOOLONG);
  unsigned char disk[31]; memset(disk, 0x8e, 31); char small[10];
  CHECK_EQ(vf_name_to_utf8(disk, 31, small, sizeof small), -ENAMETOOLONG);
  CHECK_EQ(vf_name_to_utf8(disk, 31, u, sizeof u), 93);
}

static void unrepresentable(void) {
  unsigned char m[32]; size_t n = 0;
  CHECK_EQ(from("\xe4\xb8\x80", m, &n), -EINVAL);   /* U+4E00 */
  CHECK_EQ(from("", m, &n), -EINVAL);
  CHECK_EQ(from("e\xcc\x84", m, &n), -EINVAL);      /* e with a macron: MacRoman has none */
  CHECK_EQ(from("\xcc\x81", m, &n), -EINVAL);       /* a combining mark with no base */
  CHECK_EQ(from("\xc3", m, &n), -EINVAL);           /* truncated UTF-8 */
  CHECK_EQ(from("\xc0\xaf", m, &n), -EINVAL);       /* overlong '/' */
}

int main(void) {
  every_byte_round_trips(); apple_table_values(); slash_and_colon_swap(); icon_file(); lengths(); unrepresentable();
  return CHECK_DONE();
}
