#include <core/ssh/include/ssh_client.h>

#include <stdio.h>

int main(void) {
  SshClient* client = ssh_client_new();

  if (client == NULL) {
    goto clean_up;
  }

  if (!ssh_client_connect(client, "bot.local", "bot")) {
    goto clean_up;
  }

  if (!ssh_client_verify_host(client)) {
    goto clean_up;
  }

  if (!ssh_client_auth_password(client)) {
    goto clean_up;
  }

  if (!ssh_client_run_shell(client)) {
    fprintf(stderr, "Error show remote processess: %s\n",
            ssh_client_error(client));
    goto clean_up;
  }

clean_up:
  ssh_client_free(client);

  return 0;
}
