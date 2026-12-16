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
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#define POLL_TIMEOUT 30
#define CHAT_CONNECTIONS_CAPACITY 10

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

typedef struct ChatConnections ChatConnections ;
struct ChatConnections {
  u32 capacity;
  u32 count;
  i64 ids[CHAT_CONNECTIONS_CAPACITY];
};

typedef struct WakeConnection WakeConnection;
struct WakeConnection {
  const char* wake_mac;
  const char* wake_broadcast;
};


typedef struct TelegeramBot TelegeramBot;
struct TelegeramBot {
  bool ssh_client_connected;
  SshClient* ssh_client;
  ChatConnections* connections;
  WakeConnection* pc;
  i64 ssh_chat_id;
};

TelegeramBot* telegram_bot_new(MemArena* arena, const char* TOKEN);
void telegram_bot_clean_up(TelegeramBot* bot);

void telegram_connect_ssh_client(TelegeramBot* bot, const char* host, const char* user);
void telegram_disconnect_ssh_client(TelegeramBot* bot);
void telegram_connect_chat(TelegeramBot* bot, i64 chat_id);
void telegram_connect_pc_wake_lan(TelegeramBot* bot, const char* broadcast, const char* mac);

CURL* curl_get(void);
struct json_object* api_call(TelegeramBot* bot, const char* method, const char* params, int post);
int poll_updates(TelegeramBot* bot, i64* offset);

JsonArray* json_array_new(MemArena* arena, u32 capacity);
bool json_array_push(JsonArray* array, struct json_object* item);
