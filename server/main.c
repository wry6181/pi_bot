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
static _Atomic bool wake_running;
static _Atomic int wake_generation;
//static long long ALLOWED_CHAT_ID;
static i32 ssh_chat_id;
//static SshSession ssh;
static _Thread_local CURL* curl;
static _Thread_local MemArena* scratch;


int main(int argc, const char* args[]) {

    MemArena* bot_arena = arena_create(MByte(10));

    if(argc != 3) {
        printf("Not enought argument !\n");
        return -1;
    }
    TOKEN = args[1];
    const char* id = args[2];
    i64 chat_id = (i64)strtoull(id, NULL, 10);

    TelegeramBot* bot_bob = telegram_bot_new(bot_arena, TOKEN);

    for(int i = 0; i < argc; ++i) {
        printf("%s\n", args[i]);
    }

    printf("%lli\n", chat_id);

    telegram_connect_chat(bot_bob, chat_id);
    telegram_connect_pc_wake_lan(bot_bob, WAKE_BROADCAST, WAKE_MAC);

    //telegram_connect_ssh_client(bot_bob, "192.168.0.157", "sb");




//   String8 result = ssh_client_run_command(client, "ls -l");
//
//   printf("%.*s", STR8_FMT(result));
//
//   if (str8_is_empty(result)) {
//     fprintf(stderr, "Error show remote processess: %s\n", ssh_client_error(client));
//     goto clean_up;
//   }
//
// clean_up:
//   ssh_client_free(client);
//

//const char* chat_id = "6327152454";

if (!TOKEN /*|| !chat_id*/) {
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

char* end = NULL;
//ALLOWED_CHAT_ID = strtoll(chat_id, &end, 10);

//if (!*chat_id || !end || *end != '\0') {
//  fprintf(stderr, "Invalid ALLOWED_CHAT_ID\n");
//  return 1;
//}

// ssh_session_init(&ssh);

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

if (scratch) {
  arena_destroy(scratch);
}

if (curl) {
  curl_easy_cleanup(curl);
}

curl_global_cleanup();
telegram_bot_clean_up(bot_bob);

  return 0;
}
