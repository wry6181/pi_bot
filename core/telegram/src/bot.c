#include "bot.h"
#include "arena.h"
#include "json-c/json_object_iterator.h"
#include "json-c/json_types.h"
#include "ssh_client.h"
#include "types.h"
#include <stdio.h>

#define MAX_RESPONSE (1024 * 1024)

static const char* _TOKEN = "";
static _Thread_local CURL* _CURL;
static _Thread_local MemArena* _SCRATCH = NULL;
static _Atomic bool wake_running;
static _Atomic int wake_generation;

JsonArray* json_array_new(MemArena* arena, u32 capacity) {
  JsonArray* array = PUSH_STRUCT(arena, JsonArray);
  struct json_object** items = PUSH_ARRAY(arena, struct json_object*, capacity);

  if (!array || !items) {
    return NULL;
  }

  array->capacity = capacity;
  array->size = 0;
  array->items = items;
  return array;
}


bool json_array_push(JsonArray* array, struct json_object* item) {
    if (!array || array->size >= array->capacity) {
        return FALSE;
    }

    array->items[array->size] = item;
    array->size++;
    return TRUE;
}

CURL* curl_get(void) {
  if (!_CURL) {
    _CURL = curl_easy_init();
  }
  return _CURL;
}

static MemArena* scratch_get(void) {
  if (!_SCRATCH) {
    _SCRATCH = arena_create(MByte(1));
  }
  return _SCRATCH;
}

static size_t write_callback(char* ptr, size_t size, size_t nmemb, void* userdata) {
  Buffer* buffer = userdata;
  size_t bytes = size * nmemb;

  if (bytes > MAX_RESPONSE - buffer->size - 1) {
    return 0;
  }

  char* next = realloc(buffer->data, buffer->size + bytes + 1);
  if (!next) {
    return 0;
  }

  buffer->data = next;
  memcpy(buffer->data + buffer->size, ptr, bytes);

  buffer->size += bytes;
  buffer->data[buffer->size] = '\0';

  return bytes;
}

struct json_object* api_call(TelegeramBot* bot, const char* method, const char* params, int post) {
  CURL* handle = curl_get();
  MemArena* arena = scratch_get();

  if (!handle || !arena) {
    return NULL;
  }

  u64 save = ARENA_SAVE_POS(arena);

  const char* token = _TOKEN;

  if (!token) {
    ARENA_RESTORE(arena, save);
    return NULL;
  }

  String8 url = str8_pushf(arena, "https://api.telegram.org/bot%s/%s%s", token, method,
                           post ? "" : (params ? params : ""));

  if (!url.data) {
    ARENA_RESTORE(arena, save);
    return NULL;
  }

  Buffer response = {0};

  curl_easy_reset(handle);

  curl_easy_setopt(handle, CURLOPT_URL, (char*)url.data);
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
    fprintf(stderr, "HTTP error: %s\n", curl_easy_strerror(result));
    free(response.data);
    return NULL;
  }

  if (http_status != 200) {
    fprintf(stderr, "HTTP status: %ld\n", http_status);
    free(response.data);
    return NULL;
  }

  struct json_object* root = json_tokener_parse(response.data ? response.data : "");

  free(response.data);

  if (!root) {
    fprintf(stderr, "Invalid JSON response\n");
    return NULL;
  }

  struct json_object* ok = NULL;

  if (!json_object_object_get_ex(root, "ok", &ok) || !json_object_get_boolean(ok)) {
    struct json_object* description = NULL;

    if (json_object_object_get_ex(root, "description", &description)) {
      fprintf(stderr, "Telegram: %s\n", json_object_get_string(description));
    }

    json_object_put(root);
    return NULL;
  }

  return root;
}

TelegeramBot* telegram_bot_new(MemArena* arena, const char* TOKEN) {
    TelegeramBot* rv = PUSH_STRUCT(arena, TelegeramBot);
    ChatConnections* conns = PUSH_STRUCT(arena, ChatConnections);
    WakeConnection* wake_con = PUSH_STRUCT(arena, WakeConnection);
    conns->capacity = CHAT_CONNECTIONS_CAPACITY;
    conns->count = 0;
    rv->ssh_client = NULL;
    rv->ssh_client_connected = FALSE;
    rv->connections = conns;
    rv->pc = wake_con;
    rv->pc->wake_broadcast = "";
    rv->pc->wake_mac = "";
    _TOKEN = TOKEN;
    return rv;
}

void telegram_bot_clean_up(TelegeramBot* bot) {
    telegram_disconnect_ssh_client(bot);
}

void telegram_connect_ssh_client(TelegeramBot* bot, const char* host, const char* user) {
    SshClient* client = ssh_client_new(MByte(32));
    if (!ssh_client_connect(client, host, user)) {
        printf("connection failed reasion: connection");
        return;
    }
    if (!ssh_client_verify_host(client)) {
        printf("connection failed reasion: verify host");
        return;
    }
    if (!ssh_client_auth_password(client)) {
        printf("connection failed reasion: auth password");
        return;
    }

    bot->ssh_client = client;
    bot->ssh_client_connected = TRUE;
}

void telegram_disconnect_ssh_client(TelegeramBot* bot) {
    if(bot->ssh_client_connected == TRUE) {
        ssh_client_clean_up(bot->ssh_client);
    }
    bot->ssh_client = NULL;
    bot->ssh_client_connected = FALSE;
}

void telegram_connect_chat(TelegeramBot* bot, i64 chat_id){
    if(bot->connections->count < bot->connections->capacity) {
     bot->connections->ids[bot->connections->count++] = chat_id;
    } else {
    printf("No more allowed chat ID \n");
    }
}

void telegram_connect_pc_wake_lan(TelegeramBot* bot, const char* broadcast, const char* mac){
     bot->pc->wake_broadcast = broadcast;
     bot->pc->wake_mac = mac;
}

static void send_message(TelegeramBot* bot, long long chat_id, const char* message) {
  CURL* handle = curl_get();
  MemArena* arena = scratch_get();

  if (!handle || !arena) {
    return;
  }

  u64 save = ARENA_SAVE_POS(arena);

  String8 chat = str8_pushf(arena, "%lld", (long long)chat_id);

  if (!chat.data) {
    ARENA_RESTORE(arena, save);
    return;
  }

  char* escaped_chat = curl_easy_escape(handle, (const char*)chat.data, 0);
  char* escaped_text = curl_easy_escape(handle, message, 0);

  if (!escaped_chat || !escaped_text) {
    curl_free(escaped_chat);
    curl_free(escaped_text);
    ARENA_RESTORE(arena, save);
    return;
  }

  String8 params = str8_pushf(arena, "chat_id=%s&text=%s", escaped_chat, escaped_text);

  curl_free(escaped_chat);
  curl_free(escaped_text);

  if (!params.data) {
    ARENA_RESTORE(arena, save);
    return;
  }

  struct json_object* response = api_call(bot, "sendMessage", (const char*)params.data, 1);

  if (response) {
    json_object_put(response);
  }

  ARENA_RESTORE(arena, save);
}

static int command_is(const char* text, const char* command) {
  size_t n = strlen(command);

  return strncmp(text, command, n) == 0 && (text[n] == '\0' || text[n] == '@' || text[n] == ' ');
}

static bool check_valid_massage(struct json_object* message, TelegramMessage* out) {
  struct json_object* chat = NULL;
  struct json_object* chat_id_obj = NULL;
  struct json_object* chat_type = NULL;
  struct json_object* text = NULL;

  if (!json_object_object_get_ex(message, "chat", &chat)) {
    return false;
  }
  if (!json_object_object_get_ex(chat, "id", &chat_id_obj)) {
    return false;
  }
  if (!json_object_object_get_ex(chat, "type", &chat_type)) {
    return false;
  }
  if (strcmp(json_object_get_string(chat_type), "private") != 0) {
    return false;
  }
  if (!json_object_object_get_ex(message, "text", &text)) {
    return false;
  }

  out->chat_id = json_object_get_int64(chat_id_obj);
  out->text = text;

  return true;
}


void make_target_user_and_host(char* buffer, u64 capacity,
                               const char* host, const char* user) {
    snprintf(buffer, capacity, "%s@%s", user, host);
}

static void handle_message(TelegeramBot* bot, struct json_object* message) {
  TelegramMessage msg;

  if (!check_valid_massage(message, &msg)) {
    return;
  }

  // Never execute commands from unauthorized users.
  i32 find = 0;
  for(; find < bot->connections->count; ++find) {
  if (msg.chat_id == (i64)bot->connections->ids[find]) {
    break;
  }
  }
  if(find == bot->connections->count) {
      fprintf(stderr, "Unauthorized access attempt\n");
      return;
  }

  i64 chat_id = msg.chat_id;
  const char* command = json_object_get_string(msg.text);

  if (command_is(command, "/start")) {
    send_message(bot, chat_id,
                 "Hello! Your Raspberry Pi bot is running.\n"
                 "Use /help to see available commands.");
  }

  else if (command_is(command, "/help")) {
    send_message(bot, chat_id,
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
                 "Plain text is sent to the SSH shell when connected.");
  }

  else if (command_is(command, "/ping")) {
    send_message(bot, chat_id, "Pong! Raspberry Pi is online.");
  }

  else if (command_is(command, "/id")) {
    MemArena* arena = scratch_get();

    if (!arena) {
      return;
    }

    u64 save = ARENA_SAVE_POS(arena);
    String8 text = str8_pushf(arena, "Chat ID: %lld", (long long)chat_id);

    if (text.data) {
      send_message(bot, chat_id, (const char*)text.data);
    }

    ARENA_RESTORE(arena, save);
  }

  else if (command_is(command, "/connect")) {
    if (ssh_client_connected(bot->ssh_client)) {
      send_message(bot, chat_id, "Already connected. Use /disconnect first.");
    } else if (atomic_load(&wake_running)) {
      send_message(bot, chat_id, "Wake-up already in progress. Please wait.");
    } else if (tcp_reachable(bot->ssh_client->target, 22)) {
      //ssh_session_stop(bot->ssh_client);
      //ssh_chat_id = chat_id;
      send_message(bot, chat_id, "Connecting to the PC...");

      if (!ssh_client_connect(bot->ssh_client, bot->ssh_client->host, bot->ssh_client->user)) {
        send_message(bot, chat_id, "Could not start the SSH session.");
      }
    } else {
      //sh_session_stop(&ssh);
      //ssh_chat_id = chat_id;

      if (!wake_on_lan(bot->pc->wake_mac, bot->pc->wake_broadcast)) {
        send_message(bot, chat_id, "PC is unreachable and the wake packet could not be sent.");
      } else {
        atomic_store(&wake_running, true);

        pthread_t thread;

        if (pthread_create(&thread, NULL, wake_connect_thread, (void*)(intptr_t)chat_id) == 0) {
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
     //ssh_session_stop(&ssh);
     send_message(chat_id, "SSH session closed.");
   }

  else if (command_is(command, "/wake")) {
    if (tcp_reachable(bot->ssh_client, 22)) {
      send_message(bot, chat_id, "PC is already reachable over SSH.");
    } else if (wake_on_lan(bot->pc->wake_mac, bot->pc->wake_broadcast)) {
      send_message(bot, chat_id, "Wake-on-LAN packet sent. The PC should wake in ~20-30s.");
    } else {
      send_message(bot, chat_id, "Could not send the Wake-on-LAN packet.");
    }
  }

  else if (command_is(command, "/sleep")) {
    if (atomic_load(&wake_running)) {
      send_message(bot, chat_id, "Wake-up is in progress. Please wait.");
    } else if (!tcp_reachable(bot->ssh_client->target, 22)) {
      send_message(bot, chat_id, "PC is not reachable. Use /wake first.");
    } else {
      atomic_fetch_add(&wake_generation, 1);
      atomic_store(&wake_running, false);
      //ssh_session_stop(bot->ssh_client);
      //ssh_chat_id = chat_id;
      send_message(bot, chat_id, "Suspending the PC...");

      pthread_t thread;

      if (pthread_create(&thread, NULL, sleep_thread, (void*)(intptr_t)chat_id) == 0) {
        pthread_detach(thread);
      } else {
        send_message(bot, chat_id, "Could not start the suspend thread.");
      }
    }
  }

  else if (ssh_session_connected(&ssh) && command[0] != '/') {
    ssh_session_send(&ssh, command);
  }

  else {
    send_message(bot, chat_id, "Unknown command. Try /help.");
  }
}

int poll_updates(TelegeramBot* bot, i64* offset) {
    MemArena* arena = scratch_get();

    if (!arena) {
        printf("arena failed \n");
      return -1;
    }

    u64 save = ARENA_SAVE_POS(arena);
    String8 params = str8_pushf(arena,
                                "?timeout=%d&offset=%lld"
                                "&allowed_updates=%%5B%%22message%%22%%5D",
                                POLL_TIMEOUT, (long long)*offset);

    if (!params.data) {
      ARENA_RESTORE(arena, save);
      printf("data failed \n");
      return -1;
    }

    struct json_object* root = api_call(bot, "getUpdates", (const char*)params.data, 0);

    ARENA_RESTORE(arena, save);

    if (!root) {
      printf("root failed \n");
      return -1;
    }

    struct json_object* updates = NULL;

    if (!json_object_object_get_ex(root, "result", &updates)) {
      json_object_put(root);
        printf("result failed \n");
      return -1;
    }

    size_t count = json_object_array_length(updates);

    for (size_t i = 0; i < count; i++) {
      struct json_object* update = json_object_array_get_idx(updates, i);

      struct json_object* update_id = NULL;
      struct json_object* message = NULL;

      if (!json_object_object_get_ex(update, "update_id", &update_id)) {
        continue;
      }

      long long id = json_object_get_int64(update_id);

      if (id >= *offset) {
        *offset = id + 1;
      }

      if (json_object_object_get_ex(update, "message", &message)) {
        handle_message(bot, message);
      }
    }

    json_object_put(root);
    return 0;
  }
