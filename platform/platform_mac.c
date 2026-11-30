#include <platform/platform.h>

#if T_PLATFORM_MAC

#  include <fcntl.h>
#  include <sys/socket.h>
#  include <unistd.h>
#  include <util.h>

pid_t platform_forkpty(int* master_fd) {
  return forkpty(master_fd, NULL, NULL, NULL);
}

int platform_socket(int domain, int type, int protocol) {
  int fd = socket(domain, type, protocol);

  if (fd < 0) {
    return -1;
  }

  int status_flags = fcntl(fd, F_GETFL, 0);

  if (status_flags < 0 || fcntl(fd, F_SETFL, status_flags | O_NONBLOCK) < 0) {
    close(fd);
    return -1;
  }

  int descriptor_flags = fcntl(fd, F_GETFD, 0);

  if (descriptor_flags < 0 ||
      fcntl(fd, F_SETFD, descriptor_flags | FD_CLOEXEC) < 0) {
    close(fd);
    return -1;
  }

  return fd;
}

#endif
