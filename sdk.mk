# Shared build settings for Kickflasher firmware.
# Include this from an example Makefile before libDaisy's core Makefile.

.DEFAULT_GOAL := all

KICKFLASHER_SDK_DIR ?= ../..

CPP_SOURCES += \
$(KICKFLASHER_SDK_DIR)/src/kickflasher.cpp \
$(KICKFLASHER_SDK_DIR)/src/kickflasher_tft.cpp \
$(KICKFLASHER_SDK_DIR)/src/kickflasher_knob.cpp \
$(KICKFLASHER_SDK_DIR)/src/kickflasher_switches.cpp \
$(KICKFLASHER_SDK_DIR)/src/kickflasher_rings.cpp \
$(KICKFLASHER_SDK_DIR)/src/kickflasher_midi.cpp

C_INCLUDES += -I$(KICKFLASHER_SDK_DIR)/src

LIBDAISY_DIR ?= $(KICKFLASHER_SDK_DIR)/libDaisy
DAISYSP_DIR  ?= $(KICKFLASHER_SDK_DIR)/DaisySP

# The pedal ships with the Daisy bootloader in internal flash. Firmware is kept
# in the 8 MB QSPI flash and copied to RAM to run, up to 480 KB. Set BOOT_QSPI
# for larger images, or BOOT_NONE for a board without the bootloader.
APP_TYPE ?= BOOT_SRAM

# The startup code differs between the types, and make would not notice a
# change of type by itself: an old object would link into an image that fails.
$(shell mkdir -p build; echo $(APP_TYPE) | cmp -s - build/app_type || echo $(APP_TYPE) > build/app_type)
build/startup_stm32h750xx.o: build/app_type

# Waits for the pedal: run this, then switch the pedal on or hold both
# footswitches. Needs dfu-util 0.10 or later.
.PHONY: flash
flash: all
	dfu-util -w -a 0 -s $(FLASH_ADDRESS):leave -D $(BUILD_DIR)/$(TARGET).bin -d ,0483:$(USBPID)
