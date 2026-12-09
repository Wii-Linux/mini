ifeq ($(strip $(WIIDEV)),)
$(error "Set WIIDEV in your environment.")
endif

ARM_TOOLCHAIN_PREFIX ?= armeb-eabi-
override PREFIX = $(WIIDEV)/bin/$(ARM_TOOLCHAIN_PREFIX)

# where everything the build makes goes, apart from the final armboot.bin
BUILDDIR ?= build

CFLAGS = -mbig-endian -mcpu=arm926ej-s -mthumb -mthumb-interwork
CFLAGS += -fomit-frame-pointer -ffunction-sections -flto
CFLAGS += -Wall -Wextra -Os -pipe -I . -isystem . -std=gnu99
# otherwise GCC turns the loop in our strlen/memcpy/memset into a call to itself
CFLAGS += -fno-tree-loop-distribute-patterns
ASFLAGS =
LDFLAGS = -mbig-endian -n -nostartfiles -nodefaultlibs -Wl,-gc-sections
# call between ARM and Thumb with BLX, not absolute-address veneers, the ELF loader is position independent
LDFLAGS += -Wl,--use-blx -flto -Os
