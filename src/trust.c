/* platform: host-agnostic -- trust.h: the path walked as the kernel and dyld walk it, one component at a time, following
 *           each symlink by hand, so that every directory the walk stands in is checked, not only the final one's */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "trust.h"

#define MAX_HOPS 32

static int root_only(const struct stat *st) {
  if (st->st_uid != 0) return 0;
  /* platform: nobody else can rename or remove root's entries in a sticky directory (10.9 may ship / as 1775 root:admin) */
  if (S_ISDIR(st->st_mode) && (st->st_mode & S_ISVTX)) return 1;
  return !(st->st_mode & S_IWOTH) && (!(st->st_mode & S_IWGRP) || st->st_gid == 0);
}

int vf_path_trusted(const char *path, char *out, size_t n) {
  char cur[PATH_MAX] = "/", rest[2 * PATH_MAX], next[PATH_MAX], link[PATH_MAX];
  struct stat st;
  int hops = 0;
  if (path[0] != '/' || strlen(path) >= sizeof rest) return -2;
  if (lstat("/", &st) != 0 || !root_only(&st)) return -1;
  snprintf(rest, sizeof rest, "%s", path);
  for (;;) {
    char *r = rest;
    while (*r == '/') r++;
    if (!*r) return -2;                           /* it ended on a directory */
    size_t cn = strcspn(r, "/"), cl = strlen(cur);
    char comp[NAME_MAX + 1];
    if (cn > NAME_MAX) return -2;
    memcpy(comp, r, cn); comp[cn] = '\0';
    memmove(rest, r + cn, strlen(r + cn) + 1);
    if (strcmp(comp, ".") == 0) continue;
    if (strcmp(comp, "..") == 0) {
      while (cl > 1 && cur[cl - 1] != '/') cl--;
      cur[cl > 1 ? cl - 1 : 1] = '\0';
      continue;
    }
    if ((size_t)snprintf(next, sizeof next, "%s%s%s", cur, cl > 1 ? "/" : "", comp) >= sizeof next) return -2;
    if (lstat(next, &st) != 0) return -2;
    if (S_ISLNK(st.st_mode)) {
      if (st.st_uid != 0) return -1;
      ssize_t ln = ++hops > MAX_HOPS ? -1 : readlink(next, link, sizeof link - 1);
      if (ln <= 0) return -2;
      link[ln] = '\0';
      size_t rl = strlen(rest);
      if ((size_t)ln + 1 + rl >= sizeof rest) return -2;
      memmove(rest + ln + 1, rest, rl + 1);
      memcpy(rest, link, (size_t)ln);
      rest[ln] = '/';
      if (link[0] == '/') strcpy(cur, "/");
      continue;
    }
    if (S_ISDIR(st.st_mode)) {
      if (!root_only(&st)) return -1;
      memcpy(cur, next, strlen(next) + 1);
      continue;
    }
    if (!S_ISREG(st.st_mode)) return -2;
    for (r = rest; *r == '/'; r++) {}
    if (*r) return -2;                            /* a file in the middle of the path */
    if (!root_only(&st)) return -1;
    if (strlen(next) >= n) return -2;
    memcpy(out, next, strlen(next) + 1);
    return 0;
  }
}
