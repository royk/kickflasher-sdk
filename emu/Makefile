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

.PHONY: all clean native interp diff check

all: native

native: kf_emu_native

interp: kf_interp_boot

diff: kf_diff

check:
	./check.sh

kf_emu_native: kf_emu.c kf_emu_cli.c kf_emu.h kf_controls.h kf_image.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ kf_emu.c kf_emu_cli.c $(LDFLAGS)

kf_check: kf_check.c kf_emu.c kf_emu.h kf_controls.h kf_image.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ kf_check.c kf_emu.c $(LDFLAGS)

kf_insn_check: kf_insn_check.c kf_insn_cases.h kf_cpu.c kf_cpu.h kf_vfp.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ kf_insn_check.c kf_cpu.c kf_vfp.c $(LDFLAGS)

kf_diff: kf_diff.c kf_emu.c kf_emu.h kf_controls.h kf_image.h kf_cpu.c kf_cpu.h kf_vfp.c kf_interp.c kf_interp.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ kf_diff.c kf_emu.c kf_cpu.c kf_vfp.c kf_interp.c $(LDFLAGS)

kf_boot_diff: kf_boot_diff.c kf_emu.c kf_emu.h kf_controls.h kf_image.h kf_cpu.c kf_cpu.h kf_vfp.c kf_interp.c kf_interp.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ kf_boot_diff.c kf_emu.c kf_cpu.c kf_vfp.c kf_interp.c $(LDFLAGS)

kf_interp_boot: kf_controls.h kf_image.h kf_jit_boot.c kf_insn_cases.h kf_interp.c kf_interp.h kf_cpu.c kf_cpu.h kf_vfp.c kf_jit.c kf_jit.h
	$(CC) $(CFLAGS) -I. -o $@ kf_jit_boot.c kf_interp.c kf_cpu.c kf_vfp.c kf_jit.c -lm

clean:
	rm -f kf_emu_native kf_diff kf_interp_boot kf_check kf_insn_check kf_boot_diff
