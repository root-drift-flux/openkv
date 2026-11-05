CC ?= gcc
AR ?= ar
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -g
CPPFLAGS ?=
LDFLAGS ?=
LDLIBS ?=
OPENHASH_DIR ?= ../openhash
WERROR ?= 0

ifeq ($(WERROR),1)
WERROR_FLAGS = -Werror
else
WERROR_FLAGS =
endif

ifeq ($(OS),Windows_NT)
PLATFORM_SRC = src/platform_win32.c
else
PLATFORM_SRC = src/platform_posix.c
endif

BUILD = build
INCLUDES = -I. -Isrc -I$(OPENHASH_DIR)
COMMON = $(CPPFLAGS) $(CFLAGS) $(WERROR_FLAGS) $(INCLUDES)
HASH_SRC = $(OPENHASH_DIR)/hashmap.c
HASH_OBJ = $(BUILD)/hashmap.o
MOCK_OBJ = $(BUILD)/mock_io.o
LIB = $(BUILD)/libopenkv.a
LIB_OBJS = $(BUILD)/openkv.o $(BUILD)/format.o $(BUILD)/platform.o
TEST_BIN = $(BUILD)/test_openkv
API_BIN = $(BUILD)/test_openkv_api
CONSUMER_C = $(BUILD)/consumer_c
CONSUMER_CPP = $(BUILD)/consumer_cpp
CXX ?= g++
STRESS_BIN = $(BUILD)/test_openkv_stress
STRESS_ARGS ?= 0x9e3779b9 20000
FUZZ_CC ?= clang
FUZZ_CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -g -O1 \
	-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer
FUZZ_TIME ?= 10
FUZZ_BIN = $(BUILD)/fuzz_openkv
BENCH_BIN = $(BUILD)/bench_openkv
BENCH_CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2 -g
BENCH_RUNS ?= 5

all: $(LIB) $(HASH_OBJ) $(MOCK_OBJ)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/openkv.o: src/openkv.c src/openkv_internal.h openkv.h $(OPENHASH_DIR)/hashmap.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(BUILD)/format.o: src/format.c src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(BUILD)/platform.o: $(PLATFORM_SRC) src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(MOCK_OBJ): src/mock_io.c src/mock_io.h src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(HASH_OBJ): $(HASH_SRC) $(OPENHASH_DIR)/hashmap.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WERROR_FLAGS) -I$(OPENHASH_DIR) -c -o $@ $<

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(TEST_BIN): tests/test_openkv.c src/openkv.c src/format.c src/mock_io.c $(PLATFORM_SRC) $(HASH_SRC) src/openkv_internal.h src/mock_io.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -DOPENKV_TESTING -DOPENHASH_TESTING $(LDFLAGS) -o $@ \
		tests/test_openkv.c src/openkv.c src/format.c src/mock_io.c $(PLATFORM_SRC) $(HASH_SRC) $(LDLIBS)

$(STRESS_BIN): tests/stress_openkv.c $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CC) $(COMMON) $(LDFLAGS) -o $@ tests/stress_openkv.c $(LIB) $(HASH_OBJ) $(LDLIBS)

$(API_BIN): tests/test_openkv_api.c $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CC) $(COMMON) $(LDFLAGS) -o $@ tests/test_openkv_api.c $(LIB) $(HASH_OBJ) $(LDLIBS)

test: $(TEST_BIN) $(API_BIN)
	./$(TEST_BIN) tests/fixtures/golden.kv
	./$(API_BIN) $(BUILD)

$(CONSUMER_C): tests/package/main.c $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Wpedantic -Werror -I. -o $@ tests/package/main.c $(LIB) $(HASH_OBJ)

$(CONSUMER_CPP): tests/package/main.cpp $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CXX) -std=c++11 -Wall -Wextra -Wpedantic -Werror -I. -o $@ tests/package/main.cpp $(LIB) $(HASH_OBJ)

$(FUZZ_BIN): fuzz/fuzz_openkv.c src/openkv.c src/format.c src/mock_io.c $(PLATFORM_SRC) $(HASH_SRC) src/openkv_internal.h src/mock_io.h | $(BUILD)
	$(FUZZ_CC) $(CPPFLAGS) $(FUZZ_CFLAGS) $(WERROR_FLAGS) -DOPENKV_TESTING -DOPENHASH_TESTING $(INCLUDES) -o $@ fuzz/fuzz_openkv.c src/openkv.c src/format.c src/mock_io.c $(PLATFORM_SRC) $(HASH_SRC)

fuzz: $(FUZZ_BIN)
	rm -rf $(BUILD)/fuzz-corpus
	mkdir -p $(BUILD)/fuzz-corpus
	cp fuzz/corpus/* $(BUILD)/fuzz-corpus/
	./$(FUZZ_BIN) $(BUILD)/fuzz-corpus -max_total_time=$(FUZZ_TIME) -max_len=4096

$(BENCH_BIN): bench/bench_openkv.c src/openkv.c src/format.c $(PLATFORM_SRC) $(HASH_SRC) src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(BENCH_CFLAGS) $(WERROR_FLAGS) $(INCLUDES) -o $@ bench/bench_openkv.c src/openkv.c src/format.c $(PLATFORM_SRC) $(HASH_SRC) $(LDLIBS)

bench: $(BENCH_BIN)
	cd $(BUILD) && ./bench_openkv $(BENCH_RUNS)

consumer: $(CONSUMER_C) $(CONSUMER_CPP)
	./$(CONSUMER_C) $(BUILD)/consumer-c.kv
	./$(CONSUMER_CPP) $(BUILD)/consumer-cpp.kv

stress: $(STRESS_BIN)
	./$(STRESS_BIN) $(STRESS_ARGS) $(BUILD)

werror:
	$(MAKE) clean
	$(MAKE) WERROR=1 all test stress
	$(MAKE) clean

clean:
	rm -rf $(BUILD)

.PHONY: all test stress consumer fuzz bench werror clean
