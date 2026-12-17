#include "ssh_client.h"
#include "arena.h"
#include "string.h"
#include "types.h"
#include <string.h>

#define SSH_KEY_DIR "/var/lib/telegram-bot/.ssh"
#define SSH_KEY_PATH SSH_KEY_DIR "/id_ed25519"
#define SSH_RSA_KEY_PATH SSH_KEY_DIR "/id_rsa"
#define SSH_KNOWN_HOSTS_PATH SSH_KEY_DIR "/known_hosts"

static char* arena_strdup_cstr(MemArena* arena, const char* text) {
  u64 length = strlen(text);
  char* copy = PUSH_ARRAY(arena, char, length + 1);

  if (!copy) {
    return NULL;
  }

  memcpy(copy, text, length);
  copy[length] = '\0';
  return copy;
}

static int verify_knownhost(ssh_session session) {
  enum ssh_known_hosts_e state;
  int rc;

  state = ssh_session_is_known_server(session);
  switch (state) {
  case SSH_KNOWN_HOSTS_OK:
    return 0;
  case SSH_KNOWN_HOSTS_CHANGED:
    fprintf(stderr, "Host key for server changed; connection stopped\n");
    return -1;
  case SSH_KNOWN_HOSTS_OTHER:
    fprintf(stderr, "Host key type differs from known_hosts; connection stopped\n");
    return -1;
  case SSH_KNOWN_HOSTS_NOT_FOUND:
  case SSH_KNOWN_HOSTS_UNKNOWN:
    rc = ssh_session_update_known_hosts(session);
    if (rc < 0) {
      fprintf(stderr, "Could not update known hosts: %s\n", ssh_get_error(session));
      return -1;
    }
    return 0;
  case SSH_KNOWN_HOSTS_ERROR:
    fprintf(stderr, "Known hosts error: %s\n", ssh_get_error(session));
    return -1;
  }

  return -1;
}

static int show_remote_processes(ssh_session session) {
  ssh_channel channel = NULL;
  int rc;
  char buffer[256];
  int nbytes;

  channel = ssh_channel_new(session);
  if (channel == NULL) {
    return SSH_ERROR;
  }

  rc = ssh_channel_open_session(channel);
  if (rc != SSH_OK) {
    ssh_channel_free(channel);
    return rc;
  }

  rc = ssh_channel_request_exec(channel, "ps aux");
  if (rc != SSH_OK) {
    ssh_channel_close(channel);
    ssh_channel_free(channel);
    return rc;
  }

  nbytes = ssh_channel_read(channel, buffer, sizeof(buffer), 0);
  while (nbytes > 0) {
    if (write(1, buffer, nbytes) != (unsigned int)nbytes) {
      ssh_channel_close(channel);
      ssh_channel_free(channel);
      return SSH_ERROR;
    }
    nbytes = ssh_channel_read(channel, buffer, sizeof(buffer), 0);
  }

  if (nbytes < 0) {
    ssh_channel_close(channel);
    ssh_channel_free(channel);
    return SSH_ERROR;
  }

  ssh_channel_send_eof(channel);
  ssh_channel_close(channel);
  ssh_channel_free(channel);

  return SSH_OK;
}

static ssh_channel shell_session(ssh_session session) {
  ssh_channel channel = NULL;
  int rc;

  channel = ssh_channel_new(session);

  if (channel == NULL) {
    return NULL;
  }

  rc = ssh_channel_open_session(channel);

  if (rc != SSH_OK) {
    ssh_channel_free(channel);
    return NULL;
  }

  return channel;
}

SshClient* ssh_client_new(u32 capacity) {
  MemArena* arena = arena_create(capacity);

  if(arena == NULL) {
      return NULL;
  }
  //SshClient* client = calloc(1, sizeof(*client));
  SshClient* client = PUSH_STRUCT(arena, SshClient);

  if (client == NULL) {
    arena_destroy(arena);
    return NULL;
  }

  client->session = ssh_new();
  client->arena = arena;
  client->host = NULL;
  client->user = NULL;
  client->target = NULL;

  if (client->session == NULL) {
    arena_destroy(arena);
    return NULL;
  }

  return client;
}

void ssh_client_clean_up(SshClient* client) {
  if (client == NULL) {
    return;
  }

  if (client->session != NULL) {
    if (ssh_is_connected(client->session)) {
      ssh_disconnect(client->session);
    }
    ssh_free(client->session);
    client->session = NULL;
  }

  arena_destroy(client->arena);
  client->arena = NULL;
}

void ssh_client_set_config(SshClient* client, const char* host, const char* user) {
  if (client == NULL || client->arena == NULL) {
    return;
  }

  if (host == NULL) {
    host = "";
  }
  if (user == NULL) {
    user = "";
  }

  char* host_copy = arena_strdup_cstr(client->arena, host);
  char* user_copy = arena_strdup_cstr(client->arena, user);

  if (host_copy == NULL || user_copy == NULL) {
    return;
  }

  u64 size = strlen(user_copy) + strlen(host_copy) + 2;
  char* target = PUSH_ARRAY(client->arena, char, size);

  if (target == NULL) {
    return;
  }

  snprintf(target, size, "%s@%s", user_copy, host_copy);

  client->host = host_copy;
  client->user = user_copy;
  client->target = target;
}

bool ssh_client_connect(SshClient* client, const char* host, const char* user) {
  if (client == NULL || client->session == NULL) {
    return FALSE;
  }

  if (host != NULL && user != NULL &&
      (client->host == NULL || client->user == NULL || strcmp(client->host, host) != 0 ||
       strcmp(client->user, user) != 0)) {
    ssh_client_set_config(client, host, user);
  }

  if (client->host == NULL || client->user == NULL || client->target == NULL) {
    return FALSE;
  }

  int verbosity = SSH_LOG_NOLOG;
  int rc;

  ssh_options_set(client->session, SSH_OPTIONS_HOST, client->host);
  ssh_options_set(client->session, SSH_OPTIONS_USER, client->user);
  ssh_options_set(client->session, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);

  if (access(SSH_KNOWN_HOSTS_PATH, R_OK) == 0 || access(SSH_KEY_DIR, W_OK) == 0) {
    ssh_options_set(client->session, SSH_OPTIONS_KNOWNHOSTS, SSH_KNOWN_HOSTS_PATH);
  }

  if (ssh_is_connected(client->session)) {
    return TRUE;
  }

  rc = ssh_connect(client->session);

  if (rc != SSH_OK) {
    fprintf(stderr, "Error connecting to %s: %s\n", client->target,
            ssh_get_error(client->session));
    return FALSE;
  }

  return TRUE;
}

void ssh_client_disconnect(SshClient* client) {
  if (client == NULL || client->session == NULL) {
    return;
  }

  if (ssh_is_connected(client->session)) {
    ssh_disconnect(client->session);
  }
}

bool ssh_client_connected(SshClient* client) {
  if (client == NULL || client->session == NULL) {
    return FALSE;
  }

  return ssh_is_connected(client->session) != 0;
}

bool ssh_client_verify_host(SshClient* client) {
  if (client == NULL || client->session == NULL) {
    return FALSE;
  }

  return verify_knownhost(client->session) == 0;
}

bool ssh_client_auth_password(SshClient* client) {
  char password[128] = {0};
  int rc;

  if (client == NULL || client->session == NULL) {
    return FALSE;
  }

  if (ssh_getpass("password: ", password, sizeof(password), 0, 0) != 0) {
    fprintf(stderr, "Could not read the password\n");
    return FALSE;
  }

  rc = ssh_userauth_password(client->session, NULL, password);

  if (rc != SSH_AUTH_SUCCESS) {
    fprintf(stderr, "Error authenticating with password: %s\n", ssh_get_error(client->session));
    return FALSE;
  }

  return TRUE;
}

static bool ssh_client_auth_key_file(SshClient* client, const char* path) {
  if (access(path, R_OK) != 0) {
    return FALSE;
  }

  ssh_key key = NULL;
  int rc = ssh_pki_import_privkey_file(path, "", NULL, NULL, &key);

  if (rc != SSH_OK) {
    return FALSE;
  }

  rc = ssh_userauth_publickey(client->session, NULL, key);
  ssh_key_free(key);
  return rc == SSH_AUTH_SUCCESS;
}

bool ssh_client_auth(SshClient* client) {
  if (client == NULL || client->session == NULL) {
    return FALSE;
  }

  if (ssh_client_auth_key_file(client, SSH_KEY_PATH) ||
      ssh_client_auth_key_file(client, SSH_RSA_KEY_PATH)) {
    return TRUE;
  }

  int rc = ssh_userauth_publickey_auto(client->session, NULL, "");

  if (rc == SSH_AUTH_SUCCESS) {
    return TRUE;
  }

  if (!isatty(STDIN_FILENO)) {
    return FALSE;
  }

  return ssh_client_auth_password(client);
}

bool ssh_client_run_shell(SshClient* client) {
  ssh_session session = client->session;
  int rc;
  char buffer[256];
  int nbytes, nwritten;

  ssh_channel channel = shell_session(session);

  if (channel == NULL) {
    return false;
  }

  rc = ssh_channel_request_pty(channel);
  if (rc != SSH_OK) {
    goto cleanup;
  }

  rc = ssh_channel_change_pty_size(channel, 80, 24);
  if (rc != SSH_OK) {
    goto cleanup;
  }

  rc = ssh_channel_request_shell(channel);
  if (rc != SSH_OK) {
    goto cleanup;
  }

  platform_terminal_raw_enable();

  while (ssh_channel_is_open(channel) && !ssh_channel_is_eof(channel)) {
    struct timeval timeout;
    ssh_channel in_channels[2], out_channels[2];
    fd_set fds;
    int maxfd;

    timeout.tv_sec = 30;
    timeout.tv_usec = 0;
    in_channels[0] = channel;
    in_channels[1] = NULL;
    FD_ZERO(&fds);
    FD_SET(0, &fds);
    maxfd = 1;


    ssh_select(in_channels, out_channels, maxfd, &fds, &timeout);

    if (out_channels[0] != NULL) {
      nbytes = ssh_channel_read(channel, buffer, sizeof(buffer), 0);
      if (nbytes < 0) {
        rc = SSH_ERROR;
        goto cleanup;
      }
      if (nbytes > 0) {
        nwritten = write(1, buffer, nbytes);
        if (nwritten != nbytes)
          goto cleanup;
      }
    }

    if (FD_ISSET(0, &fds)) {
      nbytes = read(0, buffer, sizeof(buffer));
      if (nbytes < 0) {
        rc = SSH_ERROR;
        goto cleanup;
      }
      if (nbytes > 0) {
        nwritten = ssh_channel_write(channel, buffer, nbytes);
        if (nbytes != nwritten) {
          rc = SSH_ERROR;
          goto cleanup;
        }
      }
    }
  }

  rc = SSH_OK;
  ssh_channel_send_eof(channel);

cleanup:
  platform_terminal_raw_disable();

  ssh_channel_close(channel);
  ssh_channel_free(channel);

  return rc;
}

String8 ssh_client_run_command(SshClient* client, const char* command) {
    ssh_channel channel = NULL;
    int rc;
    int bytes_count = 0;
    String8 result = {0};
    const size_t chunk = 256;
    u8 buffer[chunk];
    u64 old_pos = 0;

    channel = ssh_channel_new(client->session);
    if (channel == NULL) {
        return result;
    }

    rc = ssh_channel_open_session(channel);
    if (rc != SSH_OK) {
        goto cleanup;
    }

    rc = ssh_channel_request_exec(channel, command);
    if (rc != SSH_OK) {
        goto cleanup;
    }

    old_pos = ARENA_SAVE_POS(client->arena);
    u64 total_bytes = 0;

    while ((bytes_count = ssh_channel_read(channel, buffer, sizeof(buffer), 0)) > 0) {
        u8* iter = PUSH_ARRAY(client->arena, u8, bytes_count);
        if (!iter) {
            rc = SSH_ERROR;
            goto cleanup;
        }
        memcpy(iter, buffer, bytes_count);
        total_bytes += (u64)bytes_count;
        //if (fwrite(buffer, 1, bytes_count, stdout) != (size_t)bytes_count) {
    }

    if (bytes_count < 0) {
        rc = SSH_ERROR;
        goto cleanup;
    }

    result.data = (u8 *)client->arena + ARENA_BASE_POS + old_pos;
    result.size = total_bytes;

    rc = SSH_OK;

cleanup:
    ssh_channel_close(channel);
    ssh_channel_free(channel);

    if (rc != SSH_OK) {
        ARENA_RESTORE(client->arena, old_pos);
        result = (String8){0};
    }

    return result;
}

bool ssh_client_show_remote_processes(SshClient* client) {
  return show_remote_processes(client->session) == SSH_OK;
}

const char* ssh_client_error(SshClient* client) {
  if (client == NULL || client->session == NULL) {
    return "";
  }

  return ssh_get_error(client->session);
}
