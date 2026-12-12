#pragma once

#include "json-c/json_types.h"
#include <core/connection/include/wake.h>
#include <core/ssh/include/ssh_client.h>
#include <core/utils/include/arena.h>
#include <core/utils/include/string.h>
#include <core/utils/include/types.h>
#include <curl/curl.h>
#include <json-c/json.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define POLL_TIMEOUT 30

extern u64 ALLOWED_CHAT_ID;

typedef struct {
  char* data;
  size_t size;
} Buffer;

typedef struct {
  u32 capacity;
  u32 size;
  struct json_object** items;
} JsonArray;

typedef struct {
  i64 chat_id;
  struct json_object* text;
} TelegramMessage;

typedef struct TelegeramBot TelegeramBot;
struct TelegeramBot {
  bool ssh_client_connected;
	SshClient* ssh_client;
};

TelegeramBot* telegram_bot_new(MemArena* arena);
void telegram_bot_clean_up(TelegeramBot* bot);

void telegram_connect_ssh_client(TelegeramBot* bot, const char* host, const char* user);
void telegram_disconnect_ssh_client(TelegeramBot* bot);


CURL* curl_get(void);
struct json_object* api_call(const char* method, const char* params, int post);
int poll_updates(i64* offset);

JsonArray* json_array_new(MemArena* arena, u32 capacity);
bool json_array_push(JsonArray* array, struct json_object* item);
