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
LIB_OBJS = $(BUILD)/format.o

all: $(LIB)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/format.o: src/format.c src/openkv_internal.h openkv.h | $(BUILD)
	$(CC) $(COMMON) -c -o $@ $<

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

werror:
	$(MAKE) clean
	$(MAKE) WERROR=1 all
	$(MAKE) clean

clean:
	rm -rf $(BUILD)

.PHONY: all werror clean
