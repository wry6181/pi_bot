#define _GNU_SOURCE

#include <platform/platform.h>

#if T_PLATFORM_LINUX

#  include <pty.h>
#  include <stddef.h>
#  include <sys/socket.h>

pid_t platform_forkpty(int* master_fd) { return forkpty(master_fd, NULL, NULL, NULL); }

int platform_socket(int domain, int type, int protocol) {
  return socket(domain, type | SOCK_NONBLOCK | SOCK_CLOEXEC, protocol);
}

#endif
