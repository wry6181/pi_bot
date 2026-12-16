#pragma once

#include "types.h"
#include "arena.h"

#include <libssh/callbacks.h>
#include <libssh/libssh.h>
#include <platform/platform.h>

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

typedef struct SshClient SshClient;
struct SshClient {
  const char* host;
  const char* user;
  char* target;
  ssh_session session;
  MemArena* arena;
};

SshClient* ssh_client_new(u32 capacity);
void ssh_client_clean_up(SshClient* client);

void ssh_client_set_config(SshClient* client, const char* host, const char* user);
bool ssh_client_connect(SshClient* client, const char* host, const char* user);
void ssh_client_disconnect(SshClient* client);
bool ssh_client_connected(SshClient* client);
bool ssh_client_verify_host(SshClient* client);
bool ssh_client_auth(SshClient* client);
bool ssh_client_auth_password(SshClient* client);

bool ssh_client_run_shell(SshClient* client);
String8 ssh_client_run_command(SshClient* client, const char* command);
bool ssh_client_show_remote_processes(SshClient* client);

const char* ssh_client_error(SshClient* client);
