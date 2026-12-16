#define _POSIX_C_SOURCE 200809L

#include "bot.h"
#include "arena.h"
#include "json-c/json_object_iterator.h"
#include "json-c/json_types.h"
#include "ssh_client.h"
#include "types.h"
#include <stdio.h>

#define MAX_RESPONSE (1024 * 1024)
#define TIME_TEXT_CAP 64
#define SUSPEND_COMMAND                                                                           \
  "sid=$(loginctl list-sessions --no-legend | awk '$4==\"seat0\" {print $1; exit}'); "            \
  "[ -z \"$sid\" ] || loginctl lock-session \"$sid\" || exit 1; "                                 \
  "sleep 2; sudo -n systemctl suspend"

static const char* _TOKEN = "";
static _Thread_local CURL* _CURL;
static _Thread_local MemArena* _SCRATCH = NULL;
static _Atomic bool wake_running;
static _Atomic int wake_generation;
static _Atomic bool connect_running;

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
  UNUSED(bot);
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
    rv->ssh_chat_id = 0;
    _TOKEN = TOKEN;
    return rv;
}

void telegram_bot_clean_up(TelegeramBot* bot) {
    if (!bot) {
        return;
    }

    if (bot->ssh_client) {
        ssh_client_clean_up(bot->ssh_client);
        bot->ssh_client = NULL;
    }

    bot->ssh_client_connected = FALSE;
    bot->ssh_chat_id = 0;
}

void telegram_connect_ssh_client(TelegeramBot* bot, const char* host, const char* user) {
    if (!bot) {
        return;
    }

    if (bot->ssh_client) {
        ssh_client_clean_up(bot->ssh_client);
        bot->ssh_client = NULL;
    }

    SshClient* client = ssh_client_new(MByte(32));
    if (!client) {
        fprintf(stderr, "Could not create SSH client\n");
        return;
    }

    ssh_client_set_config(client, host, user);
    bot->ssh_client = client;
    bot->ssh_client_connected = FALSE;
}

void telegram_disconnect_ssh_client(TelegeramBot* bot) {
    if (!bot) {
        return;
    }

    if (bot->ssh_client) {
        ssh_client_disconnect(bot->ssh_client);
    }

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

static String8 format_local_time(MemArena* arena, const struct tm* local) {
  char* buffer = PUSH_ARRAY(arena, char, TIME_TEXT_CAP);

  if (!buffer) {
    return (String8){0};
  }

  size_t length = strftime(buffer, TIME_TEXT_CAP, "Local time: %Y-%m-%d %H:%M:%S", local);

  if (length == 0) {
    return (String8){0};
  }

  return (String8){(u8*)buffer, (u64)length};
}

static void thread_state_cleanup(void) {
  if (_CURL) {
    curl_easy_cleanup(_CURL);
    _CURL = NULL;
  }

  if (_SCRATCH) {
    arena_destroy(_SCRATCH);
    _SCRATCH = NULL;
  }
}

static bool ssh_connect_bot(TelegeramBot* bot) {
  if (!bot || !bot->ssh_client) {
    return FALSE;
  }

  if (ssh_client_connected(bot->ssh_client)) {
    bot->ssh_client_connected = TRUE;
    return TRUE;
  }

  if (!ssh_client_connect(bot->ssh_client, bot->ssh_client->host, bot->ssh_client->user)) {
    return FALSE;
  }

  if (!ssh_client_verify_host(bot->ssh_client)) {
    ssh_client_disconnect(bot->ssh_client);
    return FALSE;
  }

  if (!ssh_client_auth(bot->ssh_client)) {
    ssh_client_disconnect(bot->ssh_client);
    return FALSE;
  }

  bot->ssh_client_connected = TRUE;
  return TRUE;
}

static void run_ssh_command(TelegeramBot* bot, i64 chat_id, const char* command) {
  if (!bot->ssh_client || !ssh_client_connected(bot->ssh_client)) {
    return;
  }

  u64 save = ARENA_SAVE_POS(bot->ssh_client->arena);
  String8 output = ssh_client_run_command(bot->ssh_client, command);
  MemArena* arena = scratch_get();

  if (arena) {
    u64 scratch_save = ARENA_SAVE_POS(arena);

    if (!str8_is_empty(output)) {
      const char* text = str8_to_cstr(arena, output);

      if (text) {
        send_message(bot, chat_id, text);
      }
    }

    ARENA_RESTORE(arena, scratch_save);
  }

  ARENA_RESTORE(bot->ssh_client->arena, save);
}

static void* connect_ssh_thread(void* arg) {
  TelegeramBot* bot = arg;
  i64 chat_id = bot->ssh_chat_id;

  if (!ssh_connect_bot(bot)) {
    send_message(bot, chat_id,
                 "Could not connect to the SSH session. Check the terminal for a password prompt.");
  } else {
    send_message(bot, chat_id, "SSH session connected.");
  }

  atomic_store(&connect_running, FALSE);
  thread_state_cleanup();
  return NULL;
}

static void* wake_connect_thread(void* arg) {
  TelegeramBot* bot = arg;
  i64 chat_id = bot->ssh_chat_id;
  int generation = atomic_load(&wake_generation);

  for (int attempt = 1; attempt <= 12; attempt++) {
    sleep(5);

    if (atomic_load(&wake_generation) != generation) {
      break;
    }

    if (attempt == 3) {
      wake_on_lan(bot->pc->wake_mac, bot->pc->wake_broadcast);
    }

    const char* target = bot->ssh_client ? bot->ssh_client->target : NULL;

    if (!target || !*target || !tcp_reachable(target, 22)) {
      continue;
    }

    if (!ssh_client_connected(bot->ssh_client)) {
      send_message(bot, chat_id, "PC is up. Connecting over SSH...");

      if (!ssh_connect_bot(bot)) {
        send_message(bot, chat_id, "Could not start the SSH session.");
      } else {
        send_message(bot, chat_id, "SSH session connected.");
      }
    }

    atomic_store(&wake_running, FALSE);
    thread_state_cleanup();
    return NULL;
  }

  if (atomic_load(&wake_generation) == generation) {
    send_message(bot, chat_id, "PC did not wake up (Wake-on-LAN timeout).");
  }

  atomic_store(&wake_running, FALSE);
  thread_state_cleanup();
  return NULL;
}

static void* sleep_thread(void* arg) {
  TelegeramBot* bot = arg;
  i64 chat_id = bot->ssh_chat_id;

  if (!bot->ssh_client || !ssh_client_connected(bot->ssh_client)) {
    send_message(bot, chat_id, "Suspend failed: SSH is not connected.");
    thread_state_cleanup();
    return NULL;
  }

  u64 save = ARENA_SAVE_POS(bot->ssh_client->arena);
  String8 output = ssh_client_run_command(bot->ssh_client, SUSPEND_COMMAND);

  if (!str8_is_empty(output)) {
    MemArena* arena = scratch_get();

    if (arena) {
      u64 scratch_save = ARENA_SAVE_POS(arena);
      const char* text = str8_to_cstr(arena, output);

      if (text) {
        send_message(bot, chat_id, text);
      }

      ARENA_RESTORE(arena, scratch_save);
    }
  } else {
    const char* error = ssh_client_error(bot->ssh_client);

    if (error && *error) {
      send_message(bot, chat_id, error);
    } else {
      send_message(bot, chat_id, "PC is suspending.");
    }
  }

  ARENA_RESTORE(bot->ssh_client->arena, save);
  ssh_client_disconnect(bot->ssh_client);
  bot->ssh_client_connected = FALSE;
  thread_state_cleanup();
  return NULL;
}

static void handle_message(TelegeramBot* bot, struct json_object* message) {
  TelegramMessage msg;

  if (!check_valid_massage(message, &msg)) {
    return;
  }

  // Never execute commands from unauthorized users.
  u32 find = 0;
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

  if (!command) {
    return;
  }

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

  else if (command_is(command, "/time")) {
    time_t now = time(NULL);
    struct tm local;

    localtime_r(&now, &local);

    MemArena* arena = scratch_get();

    if (!arena) {
      return;
    }

    u64 save = ARENA_SAVE_POS(arena);
    String8 text = format_local_time(arena, &local);

    if (text.data) {
      send_message(bot, chat_id, (const char*)text.data);
    }

    ARENA_RESTORE(arena, save);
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
    if (!bot->ssh_client) {
      send_message(bot, chat_id, "SSH client is not configured.");
    } else if (ssh_client_connected(bot->ssh_client)) {
      send_message(bot, chat_id, "Already connected. Use /disconnect first.");
    } else if (atomic_load(&connect_running)) {
      send_message(bot, chat_id, "Connection already in progress. Please wait.");
    } else if (atomic_load(&wake_running)) {
      send_message(bot, chat_id, "Wake-up already in progress. Please wait.");
    } else if (bot->ssh_client->target && *bot->ssh_client->target &&
               tcp_reachable(bot->ssh_client->target, 22)) {
      bot->ssh_chat_id = chat_id;
      send_message(bot, chat_id, "Connecting to the PC...");
      atomic_store(&connect_running, TRUE);

      pthread_t thread;

      if (pthread_create(&thread, NULL, connect_ssh_thread, bot) == 0) {
        pthread_detach(thread);
      } else {
        atomic_store(&connect_running, FALSE);
        send_message(bot, chat_id, "Could not start the connection thread.");
      }
    } else {
      bot->ssh_chat_id = chat_id;

      if (!wake_on_lan(bot->pc->wake_mac, bot->pc->wake_broadcast)) {
        send_message(bot, chat_id, "PC is unreachable and the wake packet could not be sent.");
      } else {
        atomic_store(&wake_running, TRUE);

        pthread_t thread;

        if (pthread_create(&thread, NULL, wake_connect_thread, bot) == 0) {
          pthread_detach(thread);
          send_message(bot, chat_id, "PC looks asleep. Wake-on-LAN sent, retrying for ~60s...");
        } else {
          atomic_store(&wake_running, FALSE);
          send_message(bot, chat_id, "Could not start the wake-up retry thread.");
        }
      }
    }
  }

  else if (command_is(command, "/disconnect")) {
    atomic_fetch_add(&wake_generation, 1);
    atomic_store(&wake_running, FALSE);
    telegram_disconnect_ssh_client(bot);
    bot->ssh_chat_id = 0;
    send_message(bot, chat_id, "SSH session closed.");
  }

  else if (command_is(command, "/wake")) {
    const char* target = bot->ssh_client ? bot->ssh_client->target : NULL;

    if (!target || !*target) {
      send_message(bot, chat_id, "SSH client is not configured.");
    } else if (tcp_reachable(target, 22)) {
      send_message(bot, chat_id, "PC is already reachable over SSH.");
    } else if (wake_on_lan(bot->pc->wake_mac, bot->pc->wake_broadcast)) {
      send_message(bot, chat_id, "Wake-on-LAN packet sent. The PC should wake in ~20-30s.");
    } else {
      send_message(bot, chat_id, "Could not send the Wake-on-LAN packet.");
    }
  }

  else if (command_is(command, "/sleep")) {
    const char* target = bot->ssh_client ? bot->ssh_client->target : NULL;

    if (atomic_load(&wake_running) || atomic_load(&connect_running)) {
      send_message(bot, chat_id, "A connection operation is in progress. Please wait.");
    } else if (!target || !*target || !tcp_reachable(target, 22)) {
      send_message(bot, chat_id, "PC is not reachable. Use /wake first.");
    } else if (!bot->ssh_client || !ssh_client_connected(bot->ssh_client)) {
      send_message(bot, chat_id, "SSH is not connected. Use /connect first.");
    } else {
      atomic_fetch_add(&wake_generation, 1);
      atomic_store(&wake_running, FALSE);
      bot->ssh_chat_id = chat_id;
      send_message(bot, chat_id, "Suspending the PC...");

      pthread_t thread;

      if (pthread_create(&thread, NULL, sleep_thread, bot) == 0) {
        pthread_detach(thread);
      } else {
        send_message(bot, chat_id, "Could not start the suspend thread.");
      }
    }
  }

  else if (bot->ssh_client && ssh_client_connected(bot->ssh_client) && command[0] != '/') {
    run_ssh_command(bot, chat_id, command);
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
