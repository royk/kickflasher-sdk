# Shared build settings for Kickflasher firmware.
# Include this from an example Makefile before libDaisy's core Makefile.

KICKFLASHER_SDK_DIR ?= ../..

CPP_SOURCES += \
$(KICKFLASHER_SDK_DIR)/src/kickflasher.cpp \
$(KICKFLASHER_SDK_DIR)/src/kickflasher_tft.cpp \
$(KICKFLASHER_SDK_DIR)/src/kickflasher_rings.cpp

C_INCLUDES += -I$(KICKFLASHER_SDK_DIR)/src

LIBDAISY_DIR ?= $(KICKFLASHER_SDK_DIR)/libDaisy
DAISYSP_DIR  ?= $(KICKFLASHER_SDK_DIR)/DaisySP
