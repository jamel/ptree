CC ?= cc
CLANG_FORMAT ?= clang-format
CFLAGS ?= -std=c99 -Wall -Wextra -Wpedantic -O2
LDFLAGS ?=
LDLIBS ?=
OS ?= $(shell uname -s)

GIT_COMMIT := $(shell git --git-dir=.git rev-parse --short HEAD 2>/dev/null || printf unknown)
BUILD_DATE := $(shell date +%F)
COMMIT_STAMP := .ptree-commit

ifeq ($(OS),Linux)
  BACKEND := proc_linux.c
else ifeq ($(OS),Darwin)
  BACKEND := proc_macos.c
else
  $(error ptree supports Linux and macOS (Darwin), not "$(OS)")
endif

TARGET := ptree
SRC := ptree.c mem.c $(BACKEND)
OBJ := $(SRC:.c=.o)
TEST_PROGRAMS := \
	tests/snapshot \
	tests/render \
	tests/command_name \
	tests/sleep \
	tests/a-very-long-sleeper-name
ifeq ($(OS),Darwin)
  TEST_PROGRAMS += tests/macos
endif
ifeq ($(OS),Linux)
  TEST_PROGRAMS += tests/linux
endif

.PHONY: all test bench fmt clean FORCE

all: $(TARGET)

test: $(TARGET) $(TEST_PROGRAMS)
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

$(OBJ): %.o: %.c mem.h proc.h $(COMMIT_STAMP) Makefile
	$(CC) $(CFLAGS) -c -o $@ $<

# Refresh the stamp when HEAD changes, even if the source files did not change.
ifneq ($(GIT_COMMIT),$(shell cat $(COMMIT_STAMP) 2>/dev/null))
$(COMMIT_STAMP): FORCE
endif

$(COMMIT_STAMP):
	@printf '%s\n' '$(GIT_COMMIT)' > $@

tests/snapshot: tests/snapshot.c ptree.c mem.c mem.h proc.h
	$(CC) $(CFLAGS) -I. -o $@ $<

tests/render: tests/render.c ptree.c mem.c mem.h proc.h $(BACKEND)
	$(CC) $(CFLAGS) -I. -o $@ $< mem.c $(BACKEND)

tests/command_name: tests/command_name.c ptree.c mem.c mem.h proc.h $(BACKEND)
	$(CC) $(CFLAGS) -I. -o $@ $< mem.c $(BACKEND)

tests/macos: tests/macos.c proc_macos.c ptree.c mem.c mem.h proc.h
	$(CC) $(CFLAGS) -I. -o $@ $< mem.c

tests/linux: tests/linux.c proc_linux.c mem.c mem.h proc.h
	$(CC) $(CFLAGS) -I. -o $@ $< mem.c

tests/sleep tests/a-very-long-sleeper-name: tests/sleeper.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET) $(OBJ) $(COMMIT_STAMP) $(TEST_PROGRAMS)
