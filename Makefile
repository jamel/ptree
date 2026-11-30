CC ?= cc
CLANG_FORMAT ?= clang-format
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2
LDFLAGS ?=
LDLIBS ?=
OS ?= $(shell uname -s)

VERSION := 1.0.0
GIT_COMMIT := $(shell git --git-dir=.git rev-parse --short HEAD 2>/dev/null || printf unknown)
BUILD_DATE := $(shell date +%F)
COMMIT_STAMP := build/commit

ifeq ($(OS),Linux)
  BACKEND := src/proc_linux.c
  BACKEND_TEST := tests/test_proc_linux.c
else ifeq ($(OS),Darwin)
  BACKEND := src/proc_macos.c
  BACKEND_TEST := tests/test_proc_macos.c
else
  $(error ptree supports Linux and macOS (Darwin), not "$(OS)")
endif

TARGET := build/ptree
LIB_SRC := src/mem.c src/snapshot.c src/collect.c src/render.c src/opts.c
SRC := src/ptree.c $(LIB_SRC) $(BACKEND)
OBJ := $(SRC:src/%.c=build/%.o)
LIB_OBJ := $(LIB_SRC:src/%.c=build/%.o)
BACKEND_OBJ := $(BACKEND:src/%.c=build/%.o)
HEADERS := $(wildcard src/*.h)
UTEST_SRC := \
	tests/utest.c \
	tests/test.c \
	tests/fake_backend.c \
	tests/test_mem.c \
	tests/test_snapshot.c \
	tests/test_collect.c \
	tests/test_render.c \
	tests/test_opts.c
UTEST_OS_SRC := \
	tests/utest_os.c \
	tests/test.c \
	$(BACKEND_TEST)
TEST_PROGRAMS := \
	build/tests/utest \
	build/tests/utest-os \
	build/tests/sleep \
	build/tests/a-very-long-sleeper-name

.PHONY: all test bench fmt clean FORCE

all: $(TARGET)

test: $(TARGET) $(TEST_PROGRAMS)
	build/tests/utest
	build/tests/utest-os
	python3 tests/run.py discover -s tests -v

bench:
	BACKEND="$(BACKEND)" CC="$(CC)" CFLAGS="$(CFLAGS)" LDFLAGS="$(LDFLAGS)" LDLIBS="$(LDLIBS)" python3 bench/run.py

fmt:
	$(CLANG_FORMAT) --style=file -i $(wildcard src/*.c src/*.h bench/*.c bench/*.h tests/*.c tests/*.h)

$(TARGET): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(OBJ): override CFLAGS += \
	-DPTREE_VERSION='"$(VERSION)"' \
	-DPTREE_GIT_COMMIT='"$(GIT_COMMIT)"' \
	-DPTREE_BUILD_DATE='"$(BUILD_DATE)"'

$(OBJ): build/%.o: src/%.c $(HEADERS) $(COMMIT_STAMP) Makefile | build
	$(CC) $(CFLAGS) -c -o $@ $<

# Refresh the stamp when HEAD changes, even if the source files did not change.
ifneq ($(GIT_COMMIT),$(shell cat $(COMMIT_STAMP) 2>/dev/null))
$(COMMIT_STAMP): FORCE
endif

$(COMMIT_STAMP): | build
	@printf '%s\n' '$(GIT_COMMIT)' > $@

build/tests/utest: $(UTEST_SRC) tests/test.h tests/suites.h tests/fake_backend.h $(LIB_OBJ) $(HEADERS) | build/tests
	$(CC) $(CFLAGS) -Isrc -o $@ $(UTEST_SRC) $(LIB_OBJ) $(LDLIBS)

build/tests/utest-os: $(UTEST_OS_SRC) tests/test.h tests/suites.h build/mem.o $(BACKEND_OBJ) $(HEADERS) | build/tests
	$(CC) $(CFLAGS) -Isrc -o $@ $(UTEST_OS_SRC) build/mem.o $(BACKEND_OBJ) $(LDLIBS)

build/tests/sleep build/tests/a-very-long-sleeper-name: tests/sleeper.c | build/tests
	$(CC) $(CFLAGS) -o $@ $<

build build/tests:
	mkdir -p $@

clean:
	rm -rf build
