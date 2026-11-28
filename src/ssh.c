#define _GNU_SOURCE

#include "ssh.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define SSH_KEY "/var/lib/telegram-bot/.ssh/id_ed25519"
#define SSH_KNOWN_HOSTS "/var/lib/telegram-bot/.ssh/known_hosts"
#define OUTPUT_FLUSH_MS 300
#define OUTPUT_BUFFER_SIZE 3072

static void write_all(int fd, const char *data, size_t size) {
    while (size > 0) {
        ssize_t written = write(fd, data, size);

        if (written > 0) {
            data += written;
            size -= (size_t)written;
            continue;
        }

        if (written < 0 && errno == EINTR) {
            continue;
        }

        break;
    }
}

static void *reader_main(void *arg) {
    SshSession *session = arg;
    char buffer[OUTPUT_BUFFER_SIZE];
    size_t used = 0;

    for (;;) {
        struct pollfd pfd = {
            .fd = session->master_fd,
            .events = POLLIN,
        };

        int ready = poll(&pfd, 1, OUTPUT_FLUSH_MS);

        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (ready == 0) {
            if (used && session->on_output) {
                session->on_output(buffer, used, session->userdata);
                used = 0;
            }
            continue;
        }

        ssize_t got = read(
            session->master_fd,
            buffer + used,
            sizeof(buffer) - used
        );

        if (got > 0) {
            used += (size_t)got;
            if (used == sizeof(buffer)) {
                if (session->on_output) {
                    session->on_output(buffer, used, session->userdata);
                }
                used = 0;
            }
            continue;
        }

        if (got < 0 && (errno == EINTR || errno == EAGAIN)) {
            continue;
        }

        break;
    }

    if (used && session->on_output) {
        session->on_output(buffer, used, session->userdata);
    }

    pthread_mutex_lock(&session->lock);
    session->connected = false;
    bool requested = session->stopping;
    pthread_mutex_unlock(&session->lock);

    waitpid(session->pid, NULL, WNOHANG);

    if (session->on_exit) {
        session->on_exit(session->userdata, requested);
    }

    return NULL;
}

void ssh_session_init(SshSession *session) {
    memset(session, 0, sizeof(*session));
    session->master_fd = -1;
    pthread_mutex_init(&session->lock, NULL);
}

pid_t ssh_command_start(const char *target, const char *command) {
    pid_t pid = fork();

    if (pid != 0) {
        return pid;
    }

    int devnull = open("/dev/null", O_RDWR);

    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        close(devnull);
    }

    execlp(
        "ssh", "ssh",
        "-o", "BatchMode=yes",
        "-o", "StrictHostKeyChecking=accept-new",
        "-o", "UserKnownHostsFile=" SSH_KNOWN_HOSTS,
        "-o", "IdentitiesOnly=yes",
        "-i", SSH_KEY,
        target,
        command,
        (char *)NULL
    );

    _exit(127);
}

bool ssh_session_start(
    SshSession *session,
    const char *target,
    SshOutputFn on_output,
    SshExitFn on_exit,
    void *userdata
) {
    pthread_mutex_lock(&session->lock);

    if (session->connected) {
        pthread_mutex_unlock(&session->lock);
        return true;
    }

    int master_fd = -1;
    pid_t pid = forkpty(&master_fd, NULL, NULL, NULL);

    if (pid < 0) {
        pthread_mutex_unlock(&session->lock);
        return false;
    }

    if (pid == 0) {
        setenv("TERM", "xterm-256color", 1);
        execlp(
            "ssh", "ssh", "-tt",
            "-o", "BatchMode=yes",
            "-o", "StrictHostKeyChecking=accept-new",
            "-o", "UserKnownHostsFile=" SSH_KNOWN_HOSTS,
            "-o", "IdentitiesOnly=yes",
            "-i", SSH_KEY,
            target,
            (char *)NULL
        );
        _exit(127);
    }

    session->pid = pid;
    session->master_fd = master_fd;
    session->on_output = on_output;
    session->on_exit = on_exit;
    session->userdata = userdata;
    session->connected = true;
    session->stopping = false;

    if (pthread_create(&session->thread, NULL, reader_main, session) != 0) {
        session->connected = false;
        close(master_fd);
        session->master_fd = -1;
        kill(pid, SIGHUP);
        waitpid(pid, NULL, 0);
        pthread_mutex_unlock(&session->lock);
        return false;
    }

    session->thread_running = true;
    pthread_mutex_unlock(&session->lock);
    return true;
}

void ssh_session_send(SshSession *session, const char *text) {
    pthread_mutex_lock(&session->lock);

    if (session->connected && session->master_fd >= 0) {
        write_all(session->master_fd, text, strlen(text));
        write_all(session->master_fd, "\n", 1);
    }

    pthread_mutex_unlock(&session->lock);
}

void ssh_session_stop(SshSession *session) {
    pthread_mutex_lock(&session->lock);
    bool running = session->thread_running;
    bool was_connected = session->connected;
    pid_t pid = session->pid;
    session->stopping = true;
    session->connected = false;
    pthread_mutex_unlock(&session->lock);

    if (running) {
        if (was_connected && pid > 0) {
            kill(pid, SIGHUP);
        }

        pthread_join(session->thread, NULL);

        pthread_mutex_lock(&session->lock);
        session->thread_running = false;
        session->pid = 0;

        if (session->master_fd >= 0) {
            close(session->master_fd);
            session->master_fd = -1;
        }

        pthread_mutex_unlock(&session->lock);
    }

    if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

bool ssh_session_connected(SshSession *session) {
    pthread_mutex_lock(&session->lock);
    bool connected = session->connected;
    pthread_mutex_unlock(&session->lock);
    return connected;
}
