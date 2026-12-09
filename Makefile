CXXFLAGS ?= -O3
CPPFLAGS ?=
COMMON_FLAGS = -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
BUILD_DIR ?= build
BIN = $(BUILD_DIR)/itch-replay

.PHONY: all test demo bench sanitize clean

all: $(BIN)

$(BIN): src/main.cpp src/feed.hpp src/book.hpp
	mkdir -p $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(COMMON_FLAGS) $(CXXFLAGS) $< -o $@

$(BUILD_DIR)/demo.itch: tests/fixture.py
	mkdir -p $(BUILD_DIR)
	python3 $< $@

$(BUILD_DIR)/churn.itch: tests/fixture.py
	mkdir -p $(BUILD_DIR)
	python3 $< $@ --cycles 250000

$(BUILD_DIR)/deep.itch: tests/fixture.py
	mkdir -p $(BUILD_DIR)
	python3 $< $@ --cycles 250000 --depth 8192

test: $(BIN)
	python3 tests/test_replay.py $(BIN)

demo: $(BIN) $(BUILD_DIR)/demo.itch
	$(BIN) verify $(BUILD_DIR)/demo.itch DEMO
	$(BIN) replay $(BUILD_DIR)/demo.itch DEMO

bench: $(BIN) $(BUILD_DIR)/churn.itch $(BUILD_DIR)/deep.itch
	$(BIN) bench $(BUILD_DIR)/churn.itch DEMO 8192
	$(BIN) bench $(BUILD_DIR)/deep.itch DEMO 8192

sanitize:
	$(MAKE) BUILD_DIR=build/sanitize CXXFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' test

clean:
	rm -rf $(BUILD_DIR)
