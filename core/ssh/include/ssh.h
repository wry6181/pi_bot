#pragma once

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

typedef struct SshSession SshSession;

typedef void (*SshOutputFn)(const char* data, size_t len, void* userdata);
typedef void (*SshExitFn)(void* userdata, bool requested);

struct SshSession {
  pid_t pid;
  int master_fd;
  bool connected;
  bool stopping;
  bool thread_running;
  pthread_t thread;
  pthread_mutex_t lock;
  SshOutputFn on_output;
  SshExitFn on_exit;
  void* userdata;
};

void ssh_session_init(SshSession* session);
pid_t ssh_command_start(const char* target, const char* command);
bool ssh_session_start(SshSession* session, const char* target,
                       SshOutputFn on_output, SshExitFn on_exit,
                       void* userdata);
void ssh_session_send(SshSession* session, const char* text);
void ssh_session_stop(SshSession* session);
bool ssh_session_connected(SshSession* session);
