#pragma once

#include <stdbool.h>

bool wake_on_lan(const char *mac, const char *broadcast);
bool tcp_reachable(const char *target, unsigned short port);
