CC ?= cc
CFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -Iinclude

BUILD_DIR := build
LIB_SRCS := src/crc32.c src/kvstore.c
CLI_BIN := $(BUILD_DIR)/kvstore
TEST_BIN := $(BUILD_DIR)/test_kvstore

.PHONY: all test clean

all: $(CLI_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(CLI_BIN): $(LIB_SRCS) src/main.c include/kvstore.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LIB_SRCS) src/main.c -o $(CLI_BIN)

$(TEST_BIN): $(LIB_SRCS) tests/test_kvstore.c include/kvstore.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LIB_SRCS) tests/test_kvstore.c -o $(TEST_BIN)

test: $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf $(BUILD_DIR)
