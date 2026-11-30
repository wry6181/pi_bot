#define _DEFAULT_SOURCE

#include <platform/platform.h>

#include <stdbool.h>
#include <sys/select.h>
#include <sys/time.h>
#include <termios.h>
#include <unistd.h>

static struct termios original_termios;
static bool raw_mode_enabled = false;

void platform_terminal_raw_enable(void) {
  struct termios raw;

  if (tcgetattr(STDIN_FILENO, &original_termios) != 0) {
    return;
  }

  raw = original_termios;
  cfmakeraw(&raw);

  if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == 0) {
    raw_mode_enabled = true;
  }
}

void platform_terminal_raw_disable(void) {
  if (!raw_mode_enabled) {
    return;
  }

  tcsetattr(STDIN_FILENO, TCSAFLUSH, &original_termios);
  raw_mode_enabled = false;
}

int platform_kbhit(void) {
  struct timeval tv = {0L, 0L};
  fd_set fds;

  FD_ZERO(&fds);
  FD_SET(0, &fds);

  return select(1, &fds, NULL, NULL, &tv);
}
