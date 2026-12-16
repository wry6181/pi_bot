CC      ?= gcc

PKGS    := libcurl

JSONC_DIR  := 3th_party/json-c
LIBSSH_DIR := 3th_party/libssh

ifneq ($(wildcard $(JSONC_DIR)/lib/libjson-c.a),)
JSONC_CFLAGS := -I$(JSONC_DIR)/include
JSONC_LIBS   := $(JSONC_DIR)/lib/libjson-c.a -lm
else
JSONC_CFLAGS := $(shell pkg-config --cflags json-c)
JSONC_LIBS   := $(shell pkg-config --libs json-c)
endif

CFLAGS  := -std=c11 -Wall -Wextra -pthread -I. -iquote core/utils/include -iquote core/ssh/include -iquote core/connection/include -iquote core/telegram/include $(shell pkg-config --cflags $(PKGS)) $(JSONC_CFLAGS)
LDLIBS  := $(shell pkg-config --libs $(PKGS)) $(JSONC_LIBS) -pthread -lutil

ifneq ($(wildcard $(LIBSSH_DIR)/lib/libssh.a),)
CFLAGS += -I$(LIBSSH_DIR)/include
LDLIBS += $(LIBSSH_DIR)/lib/libssh.a $(shell pkg-config --libs openssl 2>/dev/null || echo -lcrypto)
else ifneq ($(shell pkg-config --exists libssh && echo yes),)
CFLAGS += $(shell pkg-config --cflags libssh)
LDLIBS += $(shell pkg-config --libs libssh)
else
CFLAGS += $(shell pkg-config --cflags libssh 2>/dev/null)
LDLIBS += -lssh
endif

TARGET  := telegram-bot
SRC     := server/main.c core/ssh/src/ssh.c core/ssh/src/ssh_client.c core/connection/src/wake.c core/telegram/src/bot.c core/utils/src/arena.c core/utils/src/string.c platform/platform_linux.c platform/platform_mac.c platform/terminal.c
HDRS    := $(wildcard core/*/include/*.h platform/*.h server/*.h)

BUILD       := build
DEBUG_DIR   := $(BUILD)/debug
RELEASE_DIR := $(BUILD)/release
DEBUG_BIN   := $(DEBUG_DIR)/$(TARGET)
RELEASE_BIN := $(RELEASE_DIR)/$(TARGET)

DEBUG_FLAGS   := -O0 -g3 -DDEBUG
RELEASE_FLAGS := -O2 -DNDEBUG

INSTALL := /usr/local/bin/$(TARGET)
SERVICE := telegram-bot.service

.PHONY: all debug release restart clean deps clean-deps

all: debug

debug: $(DEBUG_BIN)

release: $(RELEASE_BIN)
	@echo "Installing $(RELEASE_BIN) -> $(INSTALL)"
	sudo install -m 755 $(RELEASE_BIN) $(INSTALL).new
	sudo mv -f $(INSTALL).new $(INSTALL)
	@if systemctl cat $(SERVICE) >/dev/null 2>&1; then \
		echo "Restarting $(SERVICE)"; \
		sudo systemctl restart $(SERVICE); \
	else \
		echo "$(SERVICE) not found, skipping restart"; \
	fi

$(DEBUG_BIN): $(SRC) $(HDRS)
	@mkdir -p $(DEBUG_DIR)
	$(CC) $(CFLAGS) $(DEBUG_FLAGS) $(SRC) -o $@ $(LDLIBS)

$(RELEASE_BIN): $(SRC) $(HDRS)
	@mkdir -p $(RELEASE_DIR)
	$(CC) $(CFLAGS) $(RELEASE_FLAGS) $(SRC) -o $@.tmp $(LDLIBS)
	mv -f $@.tmp $@

restart:
	@if systemctl cat $(SERVICE) >/dev/null 2>&1; then \
		sudo systemctl restart $(SERVICE); \
	else \
		echo "$(SERVICE) not found"; \
	fi

deps:
	./3th_party/fetch.sh

clean-deps:
	rm -rf $(LIBSSH_DIR) $(JSONC_DIR)

clean:
	rm -rf $(BUILD) $(TARGET)
