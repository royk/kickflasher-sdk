# Build libDaisy, DaisySP, the examples, and the stock firmware.

LIBDAISY_DIR := libDaisy
DAISYSP_DIR  := DaisySP

EXAMPLES := $(wildcard examples/*/Makefile)
EXAMPLE_DIRS := $(patsubst %/Makefile,%,$(EXAMPLES))

.PHONY: all libs examples firmware run clean $(EXAMPLE_DIRS)

all: libs examples firmware

libs:
	$(MAKE) -C $(LIBDAISY_DIR)
	$(MAKE) -C $(DAISYSP_DIR)

examples: libs $(EXAMPLE_DIRS)

firmware: libs
	$(MAKE) -C firmware

# Build the stock firmware and open it in the browser emulator.
PORT ?= 8777
run:
	@emu/run.sh --port $(PORT)

$(EXAMPLE_DIRS):
	$(MAKE) -C $@

clean:
	$(MAKE) -C $(LIBDAISY_DIR) clean
	$(MAKE) -C $(DAISYSP_DIR) clean
	$(MAKE) -C firmware clean
	@for dir in $(EXAMPLE_DIRS); do $(MAKE) -C $$dir clean; done
