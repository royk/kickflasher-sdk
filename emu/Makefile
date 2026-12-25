# Native Kickflasher machine. Links the Unicorn build from the Python venv
# when present, otherwise a system libunicorn.

ROOT := ..
UNICORN_DIR ?= $(wildcard .venv/lib/python*/site-packages/unicorn)
UNICORN_INC := $(UNICORN_DIR)/include
UNICORN_LIB := $(UNICORN_DIR)/lib

CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -I$(UNICORN_INC)
LDFLAGS += -L$(UNICORN_LIB) -lunicorn -lm
ifeq ($(shell uname),Darwin)
LDFLAGS += -Wl,-rpath,$(abspath $(UNICORN_LIB))
endif

.PHONY: all clean native

all: native

native: kf_emu_native

kf_emu_native: kf_emu.c kf_emu_cli.c kf_emu.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ kf_emu.c kf_emu_cli.c $(LDFLAGS)

clean:
	rm -f kf_emu_native
