/* platform: host-agnostic -- how the mount program learns its server serves: a pipe the server writes one byte to */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VF_READY_H
#define VF_READY_H
#include <sys/types.h>

/* a pipe whose ends close on exec, so a helper the server runs never holds it: 0, or -1 with errno */
int vf_ready_pipe(int fds[2]);
/* the server: it serves. Writes the byte and closes FD; nothing when FD < 0 */
void vf_ready_say(int fd);
/* the mount program: 0 once SERVER says it serves on FD; non-zero when it ends without saying so, or says nothing
 * within TIMEOUT_S, when it is stopped. Either way SERVER is reaped; FD is closed */
int vf_ready_wait(pid_t server, int fd, int timeout_s);
#endif
