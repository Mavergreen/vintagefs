/* platform: host-agnostic -- ready.h */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "ready.h"

int vf_ready_pipe(int fds[2]) {
  if (pipe(fds) != 0) return -1;
  if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(fds[1], F_SETFD, FD_CLOEXEC) == 0) return 0;
  int e = errno; close(fds[0]); close(fds[1]); errno = e;
  return -1;
}

void vf_ready_say(int fd) {
  if (fd < 0) return;
  ssize_t n;
  do n = write(fd, "1", 1); while (n < 0 && errno == EINTR);
  close(fd);
}

static int reap(pid_t server, int stop) {
  int st;
  if (stop) kill(server, SIGKILL);
  else
    for (int i = 0; i < 50; i++) {  /* it said nothing and closed: it is on its way out; 5 s, then stopped */
      if (waitpid(server, &st, WNOHANG) == server) return 1;
      struct timespec t = { 0, 100 * 1000 * 1000 };
      nanosleep(&t, NULL);
    }
  kill(server, SIGKILL);
  while (waitpid(server, &st, 0) < 0 && errno == EINTR) {}
  return 1;
}

int vf_ready_wait(pid_t server, int fd, int timeout_s) {
  struct pollfd p = { fd, POLLIN, 0 };
  int r;
  do r = poll(&p, 1, timeout_s * 1000); while (r < 0 && errno == EINTR);
  char c = 0;
  ssize_t n = 0;
  if (r > 0) do n = read(fd, &c, 1); while (n < 0 && errno == EINTR);
  close(fd);
  if (n == 1 && c == '1') return 0;
  return reap(server, r == 0);
}
