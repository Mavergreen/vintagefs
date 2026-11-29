/* platform: host-agnostic -- the mount program's wait for its server (src/fs/ready.c): it returns once the server
 *           says it serves, and fails at once when the server ends without saying so, whoever else holds the pipe */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <signal.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "fs/ready.c"

static double now(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec / 1e6; }

static void says_ready(void) {
  int p[2]; CHECK_EQ(vf_ready_pipe(p), 0);
  pid_t c = fork();
  if (c == 0) { close(p[0]); vf_ready_say(p[1]); sleep(3); _exit(0); }
  close(p[1]);
  double t = now();
  CHECK_EQ(vf_ready_wait(c, p[0], 5), 0);
  CHECK(now() - t < 1);
  CHECK_EQ(waitpid(c, NULL, WNOHANG), 0);  /* still serving */
  kill(c, SIGKILL); waitpid(c, NULL, 0);
}

static void ends_without_saying(void) {
  int p[2]; CHECK_EQ(vf_ready_pipe(p), 0);
  pid_t c = fork();
  if (c == 0) { close(p[0]); usleep(200 * 1000); _exit(1); }
  close(p[1]);
  double t = now();
  CHECK(vf_ready_wait(c, p[0], 5) != 0);
  CHECK(now() - t < 1);
  CHECK(waitpid(c, NULL, WNOHANG) < 0);  /* reaped */
}

static void never_says(void) {
  int p[2]; CHECK_EQ(vf_ready_pipe(p), 0);
  pid_t c = fork();
  if (c == 0) { close(p[0]); sleep(30); _exit(0); }
  close(p[1]);
  double t = now();
  CHECK(vf_ready_wait(c, p[0], 1) != 0);
  CHECK(now() - t < 3);
  CHECK(waitpid(c, NULL, WNOHANG) < 0);  /* stopped and reaped */
}

/* a server that runs a helper (macFUSE's mount_macfuse) and then fails: the helper must not keep the pipe open */
static void a_helper_does_not_hold_it(void) {
  int p[2]; CHECK_EQ(vf_ready_pipe(p), 0);
  pid_t c = fork();
  if (c == 0) {
    close(p[0]);
    if (fork() == 0) { execl("/bin/sleep", "sleep", "4", (char *)NULL); _exit(127); }
    _exit(1);
  }
  close(p[1]);
  double t = now();
  CHECK(vf_ready_wait(c, p[0], 10) != 0);
  CHECK(now() - t < 2);
}

int main(void) {
  says_ready(); ends_without_saying(); never_says(); a_helper_does_not_hold_it();
  return CHECK_DONE();
}
