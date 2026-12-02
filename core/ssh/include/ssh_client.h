#pragma once

#include <stdbool.h>

typedef struct SshClient SshClient;

SshClient* ssh_client_new(void);
void ssh_client_free(SshClient* client);

bool ssh_client_connect(SshClient* client, const char* host, const char* user);
bool ssh_client_verify_host(SshClient* client);
bool ssh_client_auth_password(SshClient* client);

bool ssh_client_run_shell(SshClient* client);
bool ssh_client_run_command(SshClient* client, const char* command);
bool ssh_client_show_remote_processes(SshClient* client);

const char* ssh_client_error(SshClient* client);
