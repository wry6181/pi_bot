#pragma once

#include "types.h"
#include <stdbool.h>

typedef struct SshClient SshClient;

SshClient* ssh_client_new(u32 capacity);
void ssh_client_clean_up(SshClient* client);

bool ssh_client_connect(SshClient* client, const char* host, const char* user);
bool ssh_client_connected(SshClient* client);
bool ssh_client_verify_host(SshClient* client);
bool ssh_client_auth_password(SshClient* client);

bool ssh_client_run_shell(SshClient* client);
String8 ssh_client_run_command(SshClient* client, const char* command);
bool ssh_client_show_remote_processes(SshClient* client);

const char* ssh_client_error(SshClient* client);
