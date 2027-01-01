CC ?= gcc
AR ?= ar
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -g
CPPFLAGS ?=
LDFLAGS ?=
LDLIBS ?=
OPENHASH_DIR ?= ../openhash
CLANG_FORMAT ?= clang-format
CLANG_TIDY ?= clang-tidy
WERROR ?= 0
EXTRA_CFLAGS ?=
EXTRA_LDFLAGS ?=
BENCH_CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2 -g
BENCH_RUNS ?= 5
STRESS_ARGS ?= 0x9e3779b9 20000
FUZZ_CC ?= clang
FUZZ_CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -g -O1 \
	-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer
FUZZ_TIME ?= 10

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
COMMON = $(CPPFLAGS) $(CFLAGS) $(WERROR_FLAGS) $(EXTRA_CFLAGS) $(INCLUDES)
HASH_SRC = $(OPENHASH_DIR)/hashmap.c
HASH_OBJ = $(BUILD)/hashmap.o
LIB = $(BUILD)/libopenkv.a
LIB_OBJS = $(BUILD)/openkv.o $(BUILD)/format.o $(BUILD)/platform.o

TEST_BIN = $(BUILD)/test_openkv
API_BIN = $(BUILD)/test_openkv_api
STRESS_BIN = $(BUILD)/test_openkv_stress
BENCH_BIN = $(BUILD)/bench_openkv
FUZZ_BIN = $(BUILD)/fuzz_openkv
CONSUMER_C = $(BUILD)/consumer_c
CONSUMER_CPP = $(BUILD)/consumer_cpp
TEST_BINS = $(TEST_BIN) $(API_BIN)

FORMAT_SOURCES = openkv.h $(wildcard src/*.c src/*.h) $(wildcard tests/*.c) \
	$(wildcard fuzz/*.c) $(wildcard bench/*.c) \
	$(wildcard tests/package/main.c tests/package/main.cpp)

all: $(LIB) $(HASH_OBJ)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/openkv.o: src/openkv.c src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(BUILD)/format.o: src/format.c src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(BUILD)/platform.o: $(PLATFORM_SRC) src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(HASH_OBJ): $(HASH_SRC) $(OPENHASH_DIR)/hashmap.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WERROR_FLAGS) $(EXTRA_CFLAGS) -I$(OPENHASH_DIR) \
		-c -o $@ $<

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

# Internal suite: openkv and openhash are compiled with their test hooks.
$(TEST_BIN): tests/test_openkv.c src/openkv.c src/format.c src/mock_io.c \
	$(PLATFORM_SRC) $(HASH_SRC) src/openkv_internal.h src/mock_io.h | $(BUILD)
	$(CC) $(COMMON) -DOPENKV_TESTING -DOPENHASH_TESTING $(LDFLAGS) $(EXTRA_LDFLAGS) \
		-o $@ tests/test_openkv.c src/openkv.c src/format.c src/mock_io.c \
		$(PLATFORM_SRC) $(HASH_SRC) $(LDLIBS)

$(API_BIN): tests/test_openkv_api.c $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CC) $(COMMON) $(LDFLAGS) $(EXTRA_LDFLAGS) -o $@ tests/test_openkv_api.c \
		$(LIB) $(HASH_OBJ) $(LDLIBS)

$(STRESS_BIN): tests/stress_openkv.c $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CC) $(COMMON) $(LDFLAGS) $(EXTRA_LDFLAGS) -o $@ tests/stress_openkv.c \
		$(LIB) $(HASH_OBJ) $(LDLIBS)

$(BENCH_BIN): bench/bench_openkv.c src/openkv.c src/format.c $(PLATFORM_SRC) \
	$(HASH_SRC) src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(BENCH_CFLAGS) $(WERROR_FLAGS) $(INCLUDES) \
		-o $@ bench/bench_openkv.c src/openkv.c src/format.c $(PLATFORM_SRC) \
		$(HASH_SRC) $(LDLIBS)

$(FUZZ_BIN): fuzz/fuzz_openkv.c src/openkv.c src/format.c src/mock_io.c \
	$(PLATFORM_SRC) $(HASH_SRC) src/openkv_internal.h src/mock_io.h | $(BUILD)
	$(FUZZ_CC) $(CPPFLAGS) $(FUZZ_CFLAGS) $(WERROR_FLAGS) -DOPENKV_TESTING \
		-DOPENHASH_TESTING $(INCLUDES) -o $@ fuzz/fuzz_openkv.c src/openkv.c \
		src/format.c src/mock_io.c $(PLATFORM_SRC) $(HASH_SRC)

$(CONSUMER_C): tests/package/main.c $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Wpedantic -Werror -I. -o $@ tests/package/main.c \
		$(LIB) $(HASH_OBJ)

$(CONSUMER_CPP): tests/package/main.cpp $(LIB) $(HASH_OBJ) | $(BUILD)
	$(CXX) -std=c++11 -Wall -Wextra -Wpedantic -Werror -I. -o $@ \
		tests/package/main.cpp $(LIB) $(HASH_OBJ)

test: $(TEST_BINS)
	./$(TEST_BIN) tests/fixtures/golden.kv
	./$(API_BIN) $(BUILD)
	sh tests/run_tests.sh

stress: $(STRESS_BIN)
	./$(STRESS_BIN) $(STRESS_ARGS) $(BUILD)

bench: $(BENCH_BIN)
	cd $(BUILD) && ./bench_openkv $(BENCH_RUNS)

# Corpus is copied so libFuzzer's new entries never land in fuzz/corpus.
fuzz: $(FUZZ_BIN)
	rm -rf $(BUILD)/fuzz-corpus
	mkdir -p $(BUILD)/fuzz-corpus
	cp fuzz/corpus/* $(BUILD)/fuzz-corpus/
	./$(FUZZ_BIN) $(BUILD)/fuzz-corpus -max_total_time=$(FUZZ_TIME) -max_len=4096

consumer: $(CONSUMER_C) $(CONSUMER_CPP)
	./$(CONSUMER_C) $(BUILD)/consumer-c.kv
	./$(CONSUMER_CPP) $(BUILD)/consumer-cpp.kv

memcheck: $(TEST_BINS)
	valgrind --leak-check=full --error-exitcode=1 ./$(TEST_BIN) \
		tests/fixtures/golden.kv
	valgrind --leak-check=full --error-exitcode=1 ./$(API_BIN) $(BUILD)

# Runs the suites under AddressSanitizer and UBSan in a clean build tree.
sanitize:
	$(MAKE) clean
	$(MAKE) EXTRA_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" \
		EXTRA_LDFLAGS="-fsanitize=address,undefined" test stress
	$(MAKE) clean

format:
	$(CLANG_FORMAT) -i $(FORMAT_SOURCES)

format-check:
	$(CLANG_FORMAT) --dry-run --Werror $(FORMAT_SOURCES)

tidy:
	$(CLANG_TIDY) -quiet src/openkv.c -- $(CFLAGS) $(INCLUDES)
	$(CLANG_TIDY) -quiet src/format.c -- $(CFLAGS) $(INCLUDES)
	$(CLANG_TIDY) -quiet src/mock_io.c -- $(CFLAGS) $(INCLUDES)
	$(CLANG_TIDY) -quiet src/platform_posix.c -- $(CFLAGS) $(INCLUDES)
ifeq ($(OS),Windows_NT)
	$(CLANG_TIDY) -quiet src/platform_win32.c -- $(CFLAGS) $(INCLUDES)
endif
	$(CLANG_TIDY) -quiet tests/test_openkv.c -- $(CFLAGS) -DOPENKV_TESTING \
		-DOPENHASH_TESTING $(INCLUDES)
	$(CLANG_TIDY) -quiet tests/test_openkv_api.c -- $(CFLAGS) $(INCLUDES)
	$(CLANG_TIDY) -quiet tests/stress_openkv.c -- $(CFLAGS) $(INCLUDES)
	$(CLANG_TIDY) -quiet fuzz/fuzz_openkv.c -- $(CFLAGS) -DOPENKV_TESTING \
		-DOPENHASH_TESTING $(INCLUDES)
	$(CLANG_TIDY) -quiet bench/bench_openkv.c -- $(CFLAGS) $(INCLUDES)
	$(CLANG_TIDY) -quiet tests/package/main.c -- $(CFLAGS) -I.
	$(CLANG_TIDY) -quiet tests/package/main.cpp -- -std=c++17 -I.

# Warnings-as-errors build of every target, starting from a clean tree.
werror:
	$(MAKE) clean
	$(MAKE) WERROR=1 test stress bench
	$(MAKE) clean

clean:
	rm -rf $(BUILD)

.PHONY: all test stress bench fuzz consumer memcheck sanitize format \
	format-check tidy werror clean
