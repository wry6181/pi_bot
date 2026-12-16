#include "arena.h"
#include "bot.h"
#include "string.h"
#include "types.h"
#include <core/ssh/include/ssh_client.h>
#include <core/telegram/include/bot.h>

#include <stdio.h>

#define DEFAULT_SSH_TARGET "sb@192.168.0.157"
#define DEFAULT_WAKE_MAC "c8:7f:54:6f:0f:6c"
#define DEFAULT_WAKE_BROADCAST "192.168.0.255"

static const char* TOKEN;
static const char* SSH_TARGET;
static const char* WAKE_MAC;
static const char* WAKE_BROADCAST;

int main(int argc, const char* args[]) {

    const char* id;

    if (argc != 3) {
        fprintf(stderr, "Usage: %s <bot_token> <chat_id>\n", args[0]);
        TOKEN = getenv("TELEGRAM_BOT_TOKEN");
        id = getenv("ALLOWED_CHAT_ID");
    } else {
        TOKEN = args[1];
        id = args[2];
    }

    if (!TOKEN || !*TOKEN || !id || !*id) {
        fprintf(stderr, "Missing configuration\n");
        return 1;
    }

    char* end = NULL;
    i64 chat_id = strtoll(id, &end, 10);

    if (!end || *end != '\0') {
        fprintf(stderr, "Invalid chat ID\n");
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

    MemArena* bot_arena = arena_create(MByte(10));

    if (!bot_arena) {
        fprintf(stderr, "Could not create arena\n");
        return 1;
    }

    TelegeramBot* bot_bob = telegram_bot_new(bot_arena, TOKEN);

    telegram_connect_chat(bot_bob, chat_id);
    telegram_connect_pc_wake_lan(bot_bob, WAKE_BROADCAST, WAKE_MAC);

    const char* at = strchr(SSH_TARGET, '@');

    if (at && at != SSH_TARGET && *(at + 1)) {
        u64 user_length = (u64)(at - SSH_TARGET);
        char* ssh_user = PUSH_ARRAY(bot_arena, char, user_length + 1);

        if (!ssh_user) {
            fprintf(stderr, "Could not allocate SSH user\n");
            return 1;
        }

        memcpy(ssh_user, SSH_TARGET, user_length);
        ssh_user[user_length] = '\0';
        telegram_connect_ssh_client(bot_bob, at + 1, ssh_user);
    } else {
        const char* ssh_user = getenv("USER");

        if (!ssh_user || !*ssh_user) {
            ssh_user = "root";
        }

        telegram_connect_ssh_client(bot_bob, SSH_TARGET, ssh_user);
    }

if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
  return 1;
}

if (!curl_get()) {
  curl_global_cleanup();
  return 1;
}

// Remove any previous webhook so long polling works.
struct json_object* webhook = api_call(bot_bob, "deleteWebhook", "drop_pending_updates=false", 1);

if (webhook) {
  json_object_put(webhook);
}

fprintf(stdout, "Telegram bot started\n");
fflush(stdout);

i64 offset = 0;

while (1) {
  if (poll_updates(bot_bob, &offset) != 0) {
    fprintf(stderr, "Polling failed; retrying in 5 seconds\n");
    sleep(5);
  }
}

//ssh_session_stop(&ssh);

curl_global_cleanup();
telegram_bot_clean_up(bot_bob);
arena_destroy(bot_arena);

  return 0;
}
