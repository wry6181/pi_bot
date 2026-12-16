#include "ssh_client.h"
#include "arena.h"
#include "string.h"
#include "types.h"
#include <_string.h>
#include <string.h>

static _Thread_local MemArena* _SCRATCH = NULL;

static MemArena* scratch_get(void) {
  if (!_SCRATCH) {
    _SCRATCH = arena_create(MByte(1));
  }
  return _SCRATCH;
}

static int verify_knownhost(ssh_session session) {
  enum ssh_known_hosts_e state;
  unsigned char* hash = NULL;
  ssh_key srv_pubkey = NULL;
  size_t hlen;
  char buf[10];
  char* p = NULL;
  int cmp;
  int rc;

  rc = ssh_get_server_publickey(session, &srv_pubkey);
  if (rc < 0) {
    return -1;
  }

  rc = ssh_get_publickey_hash(srv_pubkey, SSH_PUBLICKEY_HASH_SHA256, &hash, &hlen);
  ssh_key_free(srv_pubkey);
  if (rc < 0) {
    return -1;
  }

  state = ssh_session_is_known_server(session);
  switch (state) {
  case SSH_KNOWN_HOSTS_OK:
    /* OK */

    break;
  case SSH_KNOWN_HOSTS_CHANGED:
    fprintf(stderr, "Host key for server changed: it is now:\n");
    ssh_print_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hlen);
    fprintf(stderr, "For security reasons, connection will be stopped\n");
    ssh_clean_pubkey_hash(&hash);

    return -1;
  case SSH_KNOWN_HOSTS_OTHER:
    fprintf(stderr,
            "The host key for this server was not found but an other"
            "type of key exists.\n");
    fprintf(stderr,
            "An attacker might change the default server key to"
            "confuse your client into thinking the key does not exist\n");
    ssh_clean_pubkey_hash(&hash);

    return -1;
  case SSH_KNOWN_HOSTS_NOT_FOUND:
    fprintf(stderr, "Could not find known host file.\n");
    fprintf(stderr,
            "If you accept the host key here, the file will be"
            "automatically created.\n");

    /* FALL THROUGH to SSH_SERVER_NOT_KNOWN behavior */

  case SSH_KNOWN_HOSTS_UNKNOWN:
    fprintf(stderr, "The server is unknown. Do you trust the host key?\n");
    fprintf(stderr, "Public key hash: ");
    ssh_print_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hlen);
    ssh_clean_pubkey_hash(&hash);
    p = fgets(buf, sizeof(buf), stdin);
    if (p == NULL) {
      return -1;
    }

    cmp = strncasecmp(buf, "yes", 3);
    if (cmp != 0) {
      return -1;
    }

    rc = ssh_session_update_known_hosts(session);
    if (rc < 0) {
      fprintf(stderr, "Error %s\n", strerror(errno));
      return -1;
    }

    break;
  case SSH_KNOWN_HOSTS_ERROR:
    fprintf(stderr, "Error %s", ssh_get_error(session));
    ssh_clean_pubkey_hash(&hash);
    return -1;
  }

  ssh_clean_pubkey_hash(&hash);
  return 0;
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
    return NULL;
  }

  client->session = ssh_new();
  client->arena = arena;
  client->host = "";
  client->user = "";
  client->target = "";

  if (client->session == NULL) {
    free(client);
    return NULL;
  }

  return client;
}

void ssh_client_clean_up(SshClient* client) {
  if (client == NULL) {
    return;
  }

  if (client->session != NULL) {
    ssh_disconnect(client->session);
    ssh_free(client->session);
  }

  arena_destroy(client->arena);
}

bool ssh_client_connected(SshClient* client) {
    int rc;
    rc = ssh_connect(client->session);
    if(rc == SSH_OK) {
        return TRUE;
    }
    return FALSE;
}

bool ssh_client_connect(SshClient* client, const char* host, const char* user) {
  int verbosity = SSH_LOG_PROTOCOL;
  int rc;

  ssh_options_set(client->session, SSH_OPTIONS_HOST, host);
  ssh_options_set(client->session, SSH_OPTIONS_USER, user);
  ssh_options_set(client->session, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);

  rc = ssh_connect(client->session);

  if (rc != SSH_OK) {
    fprintf(stderr, "Error connecting to localhost: %s\n", ssh_get_error(client->session));
    return FALSE;
  }

  String8 _host = cstr_to_str8(scratch_get(), host);
  String8 _user = cstr_to_str8(scratch_get(), user);

  u64 size = _host.size + _user.size + 2;

  client->target = PUSH_ARRAY(client->arena, char, size);

  memcpy(client->target, _user.data, client->user.size);
  client->target[_user.size] = '@';

  memcpy(client->target + _user.size + 1,
         _host.data,
         _host.size);

  client->target[size - 1] = '\0';
  client->host = host;
  client->user = user;

  return TRUE;
}

bool ssh_client_verify_host(SshClient* client) { return verify_knownhost(client->session) == 0; }

bool ssh_client_auth_password(SshClient* client) {
  char password[128] = {0};
  int rc;

  if (ssh_getpass("password: ", password, sizeof(password), 0, 0) != 0) {
    fprintf(stderr, "Could not read the password\n");
    return false;
  }

  rc = ssh_userauth_password(client->session, NULL, password);

  if (rc != SSH_AUTH_SUCCESS) {
    fprintf(stderr, "Error authenticating with password: %s\n", ssh_get_error(client->session));
    return false;
  }

  return true;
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

    u64 old_pos = ARENA_SAVE_POS(client->arena);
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
