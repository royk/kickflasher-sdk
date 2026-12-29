TARGET = Kickflasher

KICKFLASHER_SDK_DIR = ..
include $(KICKFLASHER_SDK_DIR)/sdk.mk

# After the SDK's sources: the emulator expects the display at the start of SDRAM.
CPP_SOURCES += main.cpp Ducker.cpp Delay.cpp Reverb.cpp PressScene.cpp FreezeScene.cpp $(wildcard freeze/src/*.cpp)
C_INCLUDES += -Ifreeze/include
CPP_STANDARD = -std=gnu++17

SYSTEM_FILES_DIR = $(LIBDAISY_DIR)/core
include $(SYSTEM_FILES_DIR)/Makefile
