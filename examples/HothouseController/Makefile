# For a Hothouse, not for the Kickflasher: it uses libDaisy alone, because the
# Kickflasher board class would drive pins that the Hothouse wires to its toggles.
TARGET = HothouseController
CPP_SOURCES = HothouseController.cpp

# Runs from internal flash, so it needs no bootloader.
APP_TYPE = BOOT_NONE

LIBDAISY_DIR = ../../libDaisy
SYSTEM_FILES_DIR = $(LIBDAISY_DIR)/core
include $(SYSTEM_FILES_DIR)/Makefile
