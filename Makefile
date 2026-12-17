# LAN-Tasker Makefile (owner: M1). Build in WSL/Linux.
#
#   make              build every binary whose <dir>/main.c exists -> bin/
#   make server       build one binary (also: worker, client)
#   make test         build and run unit tests (tests/unit/test_*.c)
#   make integration  run tests/integration/run_local.sh
#   make test-server  test bin/server against fake workers/clients (python3)
#   make test-client  test bin/client against bin/server (python3)
#   make debug        clean rebuild with -O0 and ASan/UBSan
#   make clean        remove build/ and bin/
#   make distclean    clean + runtime dirs (staging/, workdir.*/)
#
# Override knobs: CC, OPT, SAN, CFLAGS_EXTRA (e.g. CFLAGS_EXTRA=-DTCP_PORT=6001)

# CC has a built-in default ("cc"), so "?=" would never apply.
ifeq ($(origin CC),default)
CC := gcc
endif
OPT     ?= -O2 -g
SAN      ?=
CFLAGS   := -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic \
            -Icommon -MMD -MP $(OPT) $(SAN) $(CFLAGS_EXTRA)
# server/ headers only for server objects and queue/dispatch unit tests
SERVER_INC := -Iserver
LDFLAGS  += $(SAN)
LDLIBS   +=

BUILD := build
BIN   := bin
PROGS := server worker client

# ---- sources -------------------------------------------------------------
COMMON_SRCS := $(wildcard common/*.c)
COMMON_OBJS := $(COMMON_SRCS:%.c=$(BUILD)/%.o)

SERVER_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(wildcard server/*.c))
WORKER_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(wildcard worker/*.c))
CLIENT_OBJS := $(patsubst %.c,$(BUILD)/%.o,$(wildcard client/*.c))

TEST_SRCS := $(wildcard tests/unit/test_*.c)
TEST_BINS := $(TEST_SRCS:tests/unit/%.c=$(BIN)/%)

# Only build binaries that have a main.c yet.
READY   := $(foreach p,$(PROGS),$(if $(wildcard $(p)/main.c),$(p)))
MISSING := $(filter-out $(READY),$(PROGS))

ALL_OBJS := $(COMMON_OBJS) $(SERVER_OBJS) $(WORKER_OBJS) $(CLIENT_OBJS) \
            $(TEST_SRCS:%.c=$(BUILD)/%.o)

.PHONY: all $(PROGS) tests test test-server test-client integration debug clean distclean
# Keep objects built through pattern-rule chains (e.g. test objects).
.SECONDARY:

# ---- top-level targets ---------------------------------------------------
all: $(READY:%=$(BIN)/%)
	@: $(foreach p,$(MISSING),; echo "skip: $(p) ($(p)/main.c not written yet)")

$(PROGS):
	@if [ -f $@/main.c ]; then \
	    $(MAKE) --no-print-directory $(BIN)/$@; \
	else \
	    echo "$@: $@/main.c not written yet"; exit 1; \
	fi

tests: $(TEST_BINS)

test: tests
	@set -e; for t in $(TEST_BINS); do echo "== $$t"; ./$$t; done; \
	echo "all unit tests passed"

integration: all
	@if [ -f tests/integration/run_local.sh ]; then \
	    sh tests/integration/run_local.sh; \
	else \
	    echo "integration: tests/integration/run_local.sh not written yet"; exit 1; \
	fi

# Needs python3 and free ports; does not need the worker or client binaries.
test-server: server
	python3 tests/integration/test_server.py $(BIN)/server

# Runs the real client and server, with fake workers.
test-client: server client
	python3 tests/integration/test_client.py $(BIN)/client $(BIN)/server

debug:
	$(MAKE) clean
	$(MAKE) all tests OPT='-O0 -g' SAN='-fsanitize=address,undefined'

clean:
	rm -rf $(BUILD) $(BIN)

distclean: clean
	rm -rf staging workdir.*

# ---- link rules ----------------------------------------------------------
$(BIN)/server: $(SERVER_OBJS) $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/worker: $(WORKER_OBJS) $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/client: $(CLIENT_OBJS) $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# Unit tests link only against common/ code by default.
# Queue/dispatch tests also need their server objects (explicit recipes).
$(BIN)/test_queue: $(BUILD)/tests/unit/test_queue.o \
        $(BUILD)/server/queue.o $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/test_dispatch: $(BUILD)/tests/unit/test_dispatch.o \
        $(BUILD)/server/queue.o $(BUILD)/server/dispatch.o \
        $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# Server I/O tests (M3).
$(BIN)/test_shim: $(BUILD)/tests/unit/test_shim.o $(BUILD)/server/shim.o \
        $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/test_conn: $(BUILD)/tests/unit/test_conn.o $(BUILD)/server/conn.o \
        $(BUILD)/server/shim.o $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/test_staging: $(BUILD)/tests/unit/test_staging.o \
        $(BUILD)/server/staging.o $(BUILD)/server/conn.o \
        $(BUILD)/server/shim.o $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BIN)/test_%: $(BUILD)/tests/unit/test_%.o $(COMMON_OBJS) | $(BIN)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# ---- compile rules -------------------------------------------------------
$(BUILD)/server/%.o: server/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SERVER_INC) -c -o $@ $<

$(BUILD)/tests/unit/test_queue.o: tests/unit/test_queue.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SERVER_INC) -c -o $@ $<

$(BUILD)/tests/unit/test_dispatch.o: tests/unit/test_dispatch.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SERVER_INC) -c -o $@ $<

$(BUILD)/tests/unit/test_shim.o $(BUILD)/tests/unit/test_conn.o \
$(BUILD)/tests/unit/test_staging.o: $(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SERVER_INC) -c -o $@ $<

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BIN):
	@mkdir -p $@

-include $(ALL_OBJS:.o=.d)
