
#define _POSIX_C_SOURCE 200809L

#include <curl/curl.h>
#include <json-c/json.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

#include "types.h"
#include "arena.h"
#include "string.h"
#include "ssh.h"
#include "wake.h"

#define POLL_TIMEOUT 30
#define MAX_RESPONSE (1024 * 1024)
#define TIME_TEXT_CAP 64

typedef struct {
    char *data;
    size_t size;
} Buffer;

#define DEFAULT_SSH_TARGET "sb@192.168.0.157"
#define DEFAULT_WAKE_MAC "c8:7f:54:6f:0f:6c"
#define DEFAULT_WAKE_BROADCAST "192.168.0.255"

static const char *TOKEN;
static const char *SSH_TARGET;
static const char *WAKE_MAC;
static const char *WAKE_BROADCAST;
static _Atomic bool wake_running;
static _Atomic int wake_generation;
static long long ALLOWED_CHAT_ID;
static long long ssh_chat_id;
static SshSession ssh;
static _Thread_local CURL *curl;
static _Thread_local MemArena *scratch;

static CURL *curl_get(void) {
    if (!curl) {
        curl = curl_easy_init();
    }
    return curl;
}

static MemArena *scratch_get(void) {
    if (!scratch) {
        scratch = arena_create(MByte(1));
    }
    return scratch;
}

static size_t write_callback(
    char *ptr,
    size_t size,
    size_t nmemb,
    void *userdata
) {
    Buffer *buffer = userdata;
    size_t bytes = size * nmemb;

    if (bytes > MAX_RESPONSE - buffer->size - 1) {
        return 0;
    }

    char *next = realloc(buffer->data, buffer->size + bytes + 1);
    if (!next) {
        return 0;
    }

    buffer->data = next;
    memcpy(buffer->data + buffer->size, ptr, bytes);

    buffer->size += bytes;
    buffer->data[buffer->size] = '\0';

    return bytes;
}
static struct json_object *api_call(
    const char *method,
    const char *params,
    int post
) {
    CURL *handle = curl_get();
    MemArena *arena = scratch_get();

    if (!handle || !arena) {
        return NULL;
    }

    u64 save = ARENA_SAVE_POS(arena);

    String8 url = str8_pushf(
        arena,
        "https://api.telegram.org/bot%s/%s%s",
        TOKEN, method,
        post ? "" : (params ? params : "")
    );

    if (!url.data) {
        ARENA_RESTORE(arena, save);
        return NULL;
    }

    Buffer response = {0};

    curl_easy_reset(handle);

    curl_easy_setopt(handle, CURLOPT_URL, (char *)url.data);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 40L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);

    if (post) {
        curl_easy_setopt(handle, CURLOPT_POST, 1L);
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, params);
    }

    CURLcode result = curl_easy_perform(handle);

    long http_status = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &http_status);

    ARENA_RESTORE(arena, save);

    if (result != CURLE_OK) {
        fprintf(stderr, "HTTP error: %s\n",
                curl_easy_strerror(result));
        free(response.data);
        return NULL;
    }

    if (http_status != 200) {
        fprintf(stderr, "HTTP status: %ld\n", http_status);
        free(response.data);
        return NULL;
    }

    struct json_object *root = json_tokener_parse(
        response.data ? response.data : ""
    );

    free(response.data);

    if (!root) {
        fprintf(stderr, "Invalid JSON response\n");
        return NULL;
    }

    struct json_object *ok = NULL;

    if (!json_object_object_get_ex(root, "ok", &ok) ||
        !json_object_get_boolean(ok)) {

        struct json_object *description = NULL;

        if (json_object_object_get_ex(root, "description", &description)) {
            fprintf(stderr, "Telegram: %s\n",
                    json_object_get_string(description));
        }

        json_object_put(root);
        return NULL;
    }

    return root;
}

static void send_message(long long chat_id, const char *message) {
    CURL *handle = curl_get();
    MemArena *arena = scratch_get();

    if (!handle || !arena) {
        return;
    }

    u64 save = ARENA_SAVE_POS(arena);

    String8 chat = str8_pushf(arena, "%lld", (long long)chat_id);

    if (!chat.data) {
        ARENA_RESTORE(arena, save);
        return;
    }

    char *escaped_chat = curl_easy_escape(handle, (const char *)chat.data, 0);
    char *escaped_text = curl_easy_escape(handle, message, 0);

    if (!escaped_chat || !escaped_text) {
        curl_free(escaped_chat);
        curl_free(escaped_text);
        ARENA_RESTORE(arena, save);
        return;
    }

    String8 params = str8_pushf(
        arena,
        "chat_id=%s&text=%s",
        escaped_chat, escaped_text
    );

    curl_free(escaped_chat);
    curl_free(escaped_text);

    if (!params.data) {
        ARENA_RESTORE(arena, save);
        return;
    }

    struct json_object *response =
        api_call("sendMessage", (const char *)params.data, 1);

    if (response) {
        json_object_put(response);
    }

    ARENA_RESTORE(arena, save);
}

static String8 format_local_time(MemArena *arena, const struct tm *local) {
    char *buffer = PUSH_ARRAY(arena, char, TIME_TEXT_CAP);

    if (!buffer) {
        return (String8){0};
    }

    size_t length = strftime(
        buffer, TIME_TEXT_CAP,
        "Local time: %Y-%m-%d %H:%M:%S",
        local
    );

    if (length == 0) {
        return (String8){0};
    }

    return (String8){(u8 *)buffer, (u64)length};
}

static void thread_state_cleanup(void) {
    if (curl) {
        curl_easy_cleanup(curl);
        curl = NULL;
    }

    if (scratch) {
        arena_destroy(scratch);
        scratch = NULL;
    }
}

static String8 clean_terminal_output(MemArena *arena, const u8 *data, size_t length) {
    u8 *output = PUSH_ARRAY(arena, u8, length + 1);

    if (!output) {
        return (String8){0};
    }

    size_t used = 0;

    for (size_t i = 0; i < length;) {
        u8 c = data[i];

        if (c == 0x1b) {
            i++;

            if (i >= length) {
                break;
            }

            if (data[i] == '[') {
                i++;
                while (i < length && !(data[i] >= 0x40 && data[i] <= 0x7e)) {
                    i++;
                }
                if (i < length) {
                    i++;
                }
            } else if (data[i] == ']') {
                i++;
                while (i < length) {
                    if (data[i] == 0x07) {
                        i++;
                        break;
                    }
                    if (data[i] == 0x1b && i + 1 < length && data[i + 1] == '\\') {
                        i += 2;
                        break;
                    }
                    i++;
                }
            } else {
                i++;
            }
            continue;
        }

        if (c == '\r') {
            i++;
            continue;
        }

        if (c < 0x20 && c != '\n' && c != '\t') {
            i++;
            continue;
        }

        output[used++] = c;
        i++;
    }

    output[used] = '\0';
    return (String8){output, (u64)used};
}

static void ssh_on_output(const char *data, size_t length, void *userdata) {
    (void)userdata;
    MemArena *arena = scratch_get();

    if (!arena || !ssh_chat_id) {
        return;
    }

    u64 save = ARENA_SAVE_POS(arena);
    String8 clean = clean_terminal_output(arena, (const u8 *)data, length);

    if (clean.size > 0) {
        send_message(ssh_chat_id, (const char *)clean.data);
    }

    ARENA_RESTORE(arena, save);
}

static void ssh_on_exit(void *userdata, bool requested) {
    (void)userdata;

    if (!requested && ssh_chat_id) {
        send_message(ssh_chat_id, "SSH session ended.");
    }

    thread_state_cleanup();
}

static void *wake_connect_thread(void *arg) {
    long long chat_id = (long long)(intptr_t)arg;
    int generation = atomic_load(&wake_generation);

    for (int attempt = 1; attempt <= 12; attempt++) {
        sleep(5);

        if (atomic_load(&wake_generation) != generation) {
            break;
        }

        if (attempt == 3) {
            wake_on_lan(WAKE_MAC, WAKE_BROADCAST);
        }

        if (!tcp_reachable(SSH_TARGET, 22)) {
            continue;
        }

        if (!ssh_session_connected(&ssh)) {
            send_message(chat_id, "PC is up. Connecting over SSH...");

            if (!ssh_session_start(&ssh, SSH_TARGET, ssh_on_output, ssh_on_exit, NULL)) {
                send_message(chat_id, "Could not start the SSH session.");
            }
        }

        atomic_store(&wake_running, false);
        thread_state_cleanup();
        return NULL;
    }

    if (atomic_load(&wake_generation) == generation) {
        send_message(chat_id, "PC did not wake up (Wake-on-LAN timeout).");
    }

    atomic_store(&wake_running, false);
    thread_state_cleanup();
    return NULL;
}

static void *sleep_thread(void *arg) {
    long long chat_id = (long long)(intptr_t)arg;
    pid_t pid = ssh_command_start(
        SSH_TARGET,
        "sid=$(loginctl list-sessions --no-legend | awk '$4==\"seat0\" {print $1; exit}'); "
        "[ -z \"$sid\" ] || loginctl lock-session \"$sid\" || exit 1; "
        "sleep 2; sudo -n systemctl suspend"
    );

    if (pid < 0) {
        send_message(chat_id, "Could not start the suspend command.");
        thread_state_cleanup();
        return NULL;
    }

    int status = 0;

    for (int attempt = 0; attempt < 50; attempt++) {
        pid_t done = waitpid(pid, &status, WNOHANG);

        if (done == pid) {
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                send_message(chat_id, "PC is suspending.");
            } else {
                send_message(chat_id, "Suspend failed (lock or NOPASSWD sudo rule).");
            }

            thread_state_cleanup();
            return NULL;
        }

        struct timespec delay = {
            .tv_sec = 0,
            .tv_nsec = 100 * 1000 * 1000,
        };
        nanosleep(&delay, NULL);
    }

    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    send_message(chat_id, "Suspend command sent; the PC should be going to sleep.");
    thread_state_cleanup();
    return NULL;
}

static int command_is(const char *text, const char *command) {
    size_t n = strlen(command);

    return strncmp(text, command, n) == 0 &&
        (text[n] == '\0' ||
         text[n] == '@' ||
         text[n] == ' ');
}

static void handle_message(
    struct json_object *message
) {
    struct json_object *chat = NULL;
    struct json_object *text = NULL;
    struct json_object *chat_id_obj = NULL;
    struct json_object *chat_type = NULL;

    if (!json_object_object_get_ex(message, "chat", &chat)) {
        return;
    }

    if (!json_object_object_get_ex(chat, "id", &chat_id_obj)) {
        return;
    }

    if (!json_object_object_get_ex(chat, "type", &chat_type)) {
        return;
    }

    if (strcmp(json_object_get_string(chat_type), "private") != 0) {
        return;
    }

    long long chat_id = json_object_get_int64(chat_id_obj);

    // Never execute commands from unauthorized users.
    if (chat_id != ALLOWED_CHAT_ID) {
        fprintf(stderr, "Unauthorized access attempt\n");
        return;
    }

    if (!json_object_object_get_ex(message, "text", &text)) {
        return;
    }

    const char *command = json_object_get_string(text);

    if (command_is(command, "/start")) {
        send_message(chat_id,
            "Hello! Your Raspberry Pi bot is running.\n"
            "Use /help to see available commands."
        );
    }

    else if (command_is(command, "/help")) {
        send_message(chat_id,
            "Available commands:\n"
            "/start - Start the bot\n"
            "/help - Show commands\n"
            "/ping - Check connectivity\n"
            "/time - Current local time\n"
            "/connect - SSH shell to the PC (auto-wake)\n"
            "/disconnect - Close the SSH shell\n"
            "/wake - Send a Wake-on-LAN packet\n"
            "/sleep - Suspend the PC\n"
            "/id - Show your chat ID\n"
            "Plain text is sent to the SSH shell when connected."
        );
    }

    else if (command_is(command, "/ping")) {
        send_message(chat_id, "Pong! Raspberry Pi is online.");
    }

    else if (command_is(command, "/time")) {
        time_t now = time(NULL);
        struct tm local;

        localtime_r(&now, &local);

        MemArena *arena = scratch_get();

        if (!arena) {
            return;
        }

        u64 save = ARENA_SAVE_POS(arena);
        String8 text = format_local_time(arena, &local);

        if (text.data) {
            send_message(chat_id, (const char *)text.data);
        }

        ARENA_RESTORE(arena, save);
    }

    else if (command_is(command, "/id")) {
        MemArena *arena = scratch_get();

        if (!arena) {
            return;
        }

        u64 save = ARENA_SAVE_POS(arena);
        String8 text = str8_pushf(arena, "Chat ID: %lld", (long long)chat_id);

        if (text.data) {
            send_message(chat_id, (const char *)text.data);
        }

        ARENA_RESTORE(arena, save);
    }

    else if (command_is(command, "/connect")) {
        if (ssh_session_connected(&ssh)) {
            send_message(chat_id, "Already connected. Use /disconnect first.");
        } else if (atomic_load(&wake_running)) {
            send_message(chat_id, "Wake-up already in progress. Please wait.");
        } else if (tcp_reachable(SSH_TARGET, 22)) {
            ssh_session_stop(&ssh);
            ssh_chat_id = chat_id;
            send_message(chat_id, "Connecting to the PC...");

            if (!ssh_session_start(&ssh, SSH_TARGET, ssh_on_output, ssh_on_exit, NULL)) {
                send_message(chat_id, "Could not start the SSH session.");
            }
        } else {
            ssh_session_stop(&ssh);
            ssh_chat_id = chat_id;

            if (!wake_on_lan(WAKE_MAC, WAKE_BROADCAST)) {
                send_message(chat_id, "PC is unreachable and the wake packet could not be sent.");
            } else {
                atomic_store(&wake_running, true);

                pthread_t thread;

                if (pthread_create(
                        &thread,
                        NULL,
                        wake_connect_thread,
                        (void *)(intptr_t)chat_id
                    ) == 0) {
                    pthread_detach(thread);
                    send_message(chat_id, "PC looks asleep. Wake-on-LAN sent, retrying for ~60s...");
                } else {
                    atomic_store(&wake_running, false);
                    send_message(chat_id, "Could not start the wake-up retry thread.");
                }
            }
        }
    }

    else if (command_is(command, "/disconnect")) {
        atomic_fetch_add(&wake_generation, 1);
        atomic_store(&wake_running, false);
        ssh_session_stop(&ssh);
        send_message(chat_id, "SSH session closed.");
    }

    else if (command_is(command, "/wake")) {
        if (tcp_reachable(SSH_TARGET, 22)) {
            send_message(chat_id, "PC is already reachable over SSH.");
        } else if (wake_on_lan(WAKE_MAC, WAKE_BROADCAST)) {
            send_message(chat_id, "Wake-on-LAN packet sent. The PC should wake in ~20-30s.");
        } else {
            send_message(chat_id, "Could not send the Wake-on-LAN packet.");
        }
    }

    else if (command_is(command, "/sleep")) {
        if (atomic_load(&wake_running)) {
            send_message(chat_id, "Wake-up is in progress. Please wait.");
        } else if (!tcp_reachable(SSH_TARGET, 22)) {
            send_message(chat_id, "PC is not reachable. Use /wake first.");
        } else {
            atomic_fetch_add(&wake_generation, 1);
            atomic_store(&wake_running, false);
            ssh_session_stop(&ssh);
            ssh_chat_id = chat_id;
            send_message(chat_id, "Suspending the PC...");

            pthread_t thread;

            if (pthread_create(
                    &thread,
                    NULL,
                    sleep_thread,
                    (void *)(intptr_t)chat_id
                ) == 0) {
                pthread_detach(thread);
            } else {
                send_message(chat_id, "Could not start the suspend thread.");
            }
        }
    }

    else if (ssh_session_connected(&ssh) && command[0] != '/') {
        ssh_session_send(&ssh, command);
    }

    else {
        send_message(chat_id,
            "Unknown command. Try /help."
        );
    }
}

static int poll_updates(i64 *offset) {
    MemArena *arena = scratch_get();

    if (!arena) {
        return -1;
    }

    u64 save = ARENA_SAVE_POS(arena);
    String8 params = str8_pushf(
        arena,
        "?timeout=%d&offset=%lld"
        "&allowed_updates=%%5B%%22message%%22%%5D",
        POLL_TIMEOUT, (long long)*offset
    );

    if (!params.data) {
        ARENA_RESTORE(arena, save);
        return -1;
    }

    struct json_object *root =
        api_call("getUpdates", (const char *)params.data, 0);

    ARENA_RESTORE(arena, save);

    if (!root) {
        return -1;
    }

    struct json_object *updates = NULL;

    if (!json_object_object_get_ex(root, "result", &updates)) {
        json_object_put(root);
        return -1;
    }

    size_t count = json_object_array_length(updates);

    for (size_t i = 0; i < count; i++) {
        struct json_object *update =
            json_object_array_get_idx(updates, i);

        struct json_object *update_id = NULL;
        struct json_object *message = NULL;

        if (!json_object_object_get_ex(
                update, "update_id", &update_id)) {
            continue;
        }

        long long id = json_object_get_int64(update_id);

        if (id >= *offset) {
            *offset = id + 1;
        }

        if (json_object_object_get_ex(
                update, "message", &message)) {
            handle_message(message);
        }
    }

    json_object_put(root);
    return 0;
}

int main(void) {
    TOKEN = getenv("TELEGRAM_BOT_TOKEN");

    const char *chat_id = getenv("ALLOWED_CHAT_ID");

    if (!TOKEN || !chat_id) {
        fprintf(stderr, "Missing environment configuration\n");
        return 1;
    }

    SSH_TARGET = getenv("SSH_TARGET");

    if (!SSH_TARGET || !*SSH_TARGET) {
        SSH_TARGET = DEFAULT_SSH_TARGET;
    }

    WAKE_MAC = getenv("WAKE_MAC");

    if (!WAKE_MAC || !*WAKE_MAC) {
        WAKE_MAC = DEFAULT_WAKE_MAC;
    }

    WAKE_BROADCAST = getenv("WAKE_BROADCAST");

    if (!WAKE_BROADCAST || !*WAKE_BROADCAST) {
        WAKE_BROADCAST = DEFAULT_WAKE_BROADCAST;
    }

    char *end = NULL;
    ALLOWED_CHAT_ID = strtoll(chat_id, &end, 10);

    if (!*chat_id || !end || *end != '\0') {
        fprintf(stderr, "Invalid ALLOWED_CHAT_ID\n");
        return 1;
    }

    ssh_session_init(&ssh);

    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        return 1;
    }

    if (!curl_get()) {
        curl_global_cleanup();
        return 1;
    }

    // Remove any previous webhook so long polling works.
    struct json_object *webhook =
        api_call("deleteWebhook", "drop_pending_updates=false", 1);

    if (webhook) {
        json_object_put(webhook);
    }


    fprintf(stdout, "Telegram bot started\n");
    fflush(stdout);

    i64 offset = 0;

    while (1) {
        if (poll_updates(&offset) != 0) {
            fprintf(stderr, "Polling failed; retrying in 5 seconds\n");
            sleep(5);
        }
    }

    ssh_session_stop(&ssh);

    if (scratch) {
        arena_destroy(scratch);
    }

    if (curl) {
        curl_easy_cleanup(curl);
    }

    curl_global_cleanup();

    return 0;
}
