CC ?= gcc
AR ?= ar
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -g
CPPFLAGS ?=
LDFLAGS ?=
LDLIBS ?=
WERROR ?= 0

ifeq ($(WERROR),1)
WERROR_FLAGS = -Werror
else
WERROR_FLAGS =
endif

BUILD = build
INCLUDES = -I. -Isrc
COMMON = $(CPPFLAGS) $(CFLAGS) $(WERROR_FLAGS) $(INCLUDES)
LIB = $(BUILD)/libopenkv.a
PLATFORM_SRC = src/platform_posix.c
ifeq ($(OS),Windows_NT)
PLATFORM_SRC = src/platform_win32.c
endif
LIB_OBJS = $(BUILD)/format.o $(BUILD)/platform.o

TEST_BIN = $(BUILD)/test_openkv

MOCK_OBJ = $(BUILD)/mock_io.o

all: $(LIB) $(MOCK_OBJ)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/format.o: src/format.c src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(BUILD)/platform.o: $(PLATFORM_SRC) src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(MOCK_OBJ): src/mock_io.c src/mock_io.h src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(TEST_BIN): tests/test_openkv.c src/format.c src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) $(LDFLAGS) -o $@ tests/test_openkv.c src/format.c $(LDLIBS)

test: $(TEST_BIN)
	./$(TEST_BIN)

werror:
	$(MAKE) clean
	$(MAKE) WERROR=1 all test
	$(MAKE) clean

clean:
	rm -rf $(BUILD)

.PHONY: all test werror clean
