/* platform: host-agnostic -- which files root may load or run: only those that every directory and symlink on the way
 *           to them, and they themselves, keep root's alone */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "check.h"
#include "trust.h"

int main(void) {
  char out[PATH_MAX], sh[PATH_MAX], dir[PATH_MAX], f[PATH_MAX + 8], l[PATH_MAX + 8];
  CHECK(realpath("/bin/sh", sh) != NULL);
  CHECK_EQ(vf_path_trusted("/bin/sh", out, sizeof out), 0);
  CHECK(strcmp(out, sh) == 0);                    /* the resolved path is the one to open */
  const char *t = getenv("TMPDIR");
  snprintf(dir, sizeof dir, "%s/vf-trust.XXXXXX", t && *t ? t : "/tmp");
  CHECK(mkdtemp(dir) != NULL);
  snprintf(f, sizeof f, "%s/lib", dir);
  FILE *fp = fopen(f, "w"); CHECK(fp != NULL); if (fp) fclose(fp);
  CHECK_EQ(vf_path_trusted(f, out, sizeof out), -1);   /* a user's own file */
  snprintf(l, sizeof l, "%s/link", dir);
  CHECK(symlink("/bin/sh", l) == 0);
  /* a link in a user's folder: the user could point it elsewhere before dyld or exec follows it */
  CHECK_EQ(vf_path_trusted(l, out, sizeof out), -1);
  CHECK_EQ(vf_path_trusted("/bin/../bin/./sh", out, sizeof out), 0);
  CHECK(strcmp(out, sh) == 0);
  CHECK_EQ(vf_path_trusted("/nonexistent/vf-lib", out, sizeof out), -2);
  CHECK_EQ(vf_path_trusted("/bin", out, sizeof out), -2);   /* a directory */
  CHECK_EQ(vf_path_trusted("bin/sh", out, sizeof out), -2); /* relative */
  CHECK_EQ(vf_path_trusted("/bin/sh", out, 4), -2);          /* no room for the answer */
  unlink(l); unlink(f); rmdir(dir);
  return CHECK_DONE();
}
