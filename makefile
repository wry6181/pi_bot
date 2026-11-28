CC      ?= gcc

PKGS    := libcurl json-c
CFLAGS  := -std=c11 -Wall -Wextra -pthread $(shell pkg-config --cflags $(PKGS))
LDLIBS  := $(shell pkg-config --libs $(PKGS)) -pthread -lutil

TARGET  := telegram-bot
SRC     := src/main.c src/arena.c src/string.c src/ssh.c src/wake.c
HDRS    := $(wildcard src/*.h)

BUILD       := build
DEBUG_DIR   := $(BUILD)/debug
RELEASE_DIR := $(BUILD)/release
DEBUG_BIN   := $(DEBUG_DIR)/$(TARGET)
RELEASE_BIN := $(RELEASE_DIR)/$(TARGET)

DEBUG_FLAGS   := -O0 -g3 -DDEBUG
RELEASE_FLAGS := -O2 -DNDEBUG

INSTALL := /usr/local/bin/$(TARGET)
SERVICE := telegram-bot.service

.PHONY: all debug release restart clean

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

clean:
	rm -rf $(BUILD) $(TARGET)
