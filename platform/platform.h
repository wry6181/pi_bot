#pragma once

#include <core/utils/include/types.h>
#include <sys/types.h>

pid_t platform_forkpty(int* master_fd);
int platform_socket(int domain, int type, int protocol);

void platform_terminal_raw_enable(void);
void platform_terminal_raw_disable(void);
int platform_kbhit(void);
