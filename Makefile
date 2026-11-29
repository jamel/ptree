CC ?= cc
CLANG_FORMAT ?= clang-format
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2
LDFLAGS ?=
LDLIBS ?=
OS ?= $(shell uname -s)

GIT_COMMIT := $(shell git --git-dir=.git rev-parse --short HEAD 2>/dev/null || printf unknown)
BUILD_DATE := $(shell date +%F)
COMMIT_STAMP := .ptree-commit

ifeq ($(OS),Linux)
  BACKEND := proc_linux.c
  BACKEND_TEST := tests/test_proc_linux.c
else ifeq ($(OS),Darwin)
  BACKEND := proc_macos.c
  BACKEND_TEST := tests/test_proc_macos.c
else
  $(error ptree supports Linux and macOS (Darwin), not "$(OS)")
endif

TARGET := ptree
LIB_SRC := mem.c snapshot.c collect.c render.c opts.c
SRC := ptree.c $(LIB_SRC) $(BACKEND)
OBJ := $(SRC:.c=.o)
LIB_OBJ := $(LIB_SRC:.c=.o)
HEADERS := mem.h proc.h proc_linux.h proc_macos.h snapshot.h collect.h render.h opts.h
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
	tests/utest \
	tests/utest-os \
	tests/snapshot \
	tests/render \
	tests/sleep \
	tests/a-very-long-sleeper-name

.PHONY: all test bench fmt clean FORCE

all: $(TARGET)

test: $(TARGET) $(TEST_PROGRAMS)
	tests/utest
	tests/utest-os
	python3 tests/run.py discover -s tests -v

bench:
	BACKEND="$(BACKEND)" CC="$(CC)" CFLAGS="$(CFLAGS)" LDFLAGS="$(LDFLAGS)" LDLIBS="$(LDLIBS)" python3 bench/run.py

fmt:
	$(CLANG_FORMAT) --style=file -i $(wildcard *.c *.h bench/*.c bench/*.h tests/*.c tests/*.h)

$(TARGET): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(OBJ): override CFLAGS += \
	-DPTREE_GIT_COMMIT='"$(GIT_COMMIT)"' \
	-DPTREE_BUILD_DATE='"$(BUILD_DATE)"'

$(OBJ): %.o: %.c $(HEADERS) $(COMMIT_STAMP) Makefile
	$(CC) $(CFLAGS) -c -o $@ $<

# Refresh the stamp when HEAD changes, even if the source files did not change.
ifneq ($(GIT_COMMIT),$(shell cat $(COMMIT_STAMP) 2>/dev/null))
$(COMMIT_STAMP): FORCE
endif

$(COMMIT_STAMP):
	@printf '%s\n' '$(GIT_COMMIT)' > $@

tests/utest: $(UTEST_SRC) tests/test.h tests/suites.h tests/fake_backend.h $(LIB_OBJ) $(HEADERS)
	$(CC) $(CFLAGS) -I. -o $@ $(UTEST_SRC) $(LIB_OBJ) $(LDLIBS)

tests/utest-os: $(UTEST_OS_SRC) tests/test.h tests/suites.h mem.o $(BACKEND:.c=.o) $(HEADERS)
	$(CC) $(CFLAGS) -I. -o $@ $(UTEST_OS_SRC) mem.o $(BACKEND:.c=.o) $(LDLIBS)

tests/snapshot: tests/snapshot.c tests/fake_backend.c tests/fake_backend.h ptree.c $(LIB_OBJ) $(HEADERS)
	$(CC) $(CFLAGS) -I. -o $@ $< tests/fake_backend.c $(LIB_OBJ)

tests/render: tests/render.c ptree.c $(LIB_OBJ) $(HEADERS) $(BACKEND)
	$(CC) $(CFLAGS) -I. -o $@ $< $(LIB_OBJ) $(BACKEND)

tests/sleep tests/a-very-long-sleeper-name: tests/sleeper.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET) $(OBJ) $(COMMIT_STAMP) $(TEST_PROGRAMS)
