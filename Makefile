include starlet.mk

# enabled usbgecko support
CFLAGS += -DCAN_HAZ_USBGECKO
# enables usbgecko input
#CFLAGS += -DCAN_HAZ_GECKO_IN
# disables debug spew over usbgecko
#CFLAGS += -DNDEBUG
# enables LFCR linefeeds for usbgecko output, useful for some terminal apps
CFLAGS += -DGECKO_LFCR
# uses the 'safe' version of the usbgecko receive and send functions
#CFLAGS += -DGECKO_SAFE
# FOR_NPLL builds the cut-down MINI that NPLL ships, in one of three roles:
#  boot:  loads NPLL (or anything else) off SD/NAND; no power management
#  self:  NPLL's own copy, kept only for power management and being hot-reloaded; no logging
#  linux: what stays resident under Linux, power management and logging only
# (not set: the full MINI)
ifneq ($(FOR_NPLL),)
CFLAGS += -DFOR_NPLL
ifeq ($(FOR_NPLL),boot)
CFLAGS += -DMINI_HOTRELOAD -DMINI_NO_PM
else ifeq ($(FOR_NPLL),self)
CFLAGS += -DMINI_HOTRELOAD -DMINI_NO_STORAGE -DNDEBUG
else ifeq ($(FOR_NPLL),linux)
CFLAGS += -DMINI_NO_STORAGE
else
$(error FOR_NPLL must be boot, self or linux)
endif
endif

ASFLAGS += -D_LANGUAGE_ASSEMBLY
CFLAGS += -DCAN_HAZ_IRQ
CFLAGS += -DCAN_HAZ_IPC
LDSCRIPT = mini.ld
LIBS = -lgcc

# elfloader builds into a folder of its own under ours
ELFLOADER_BUILDDIR = $(abspath $(BUILDDIR))/elfloader
ELFLOADER = $(ELFLOADER_BUILDDIR)/elfloader.bin
MAKEBIN = $(CURDIR)/makebin.py
CFLAGS += -I $(BUILDDIR)

# FatFs, ChaN's FAT file system module (elm-chan.org/fsw/ff), with MINI's settings in ffconf.h
CFLAGS += -I fatfs

TARGET = $(BUILDDIR)/armboot-sym.elf
TARGET_STRIPPED = $(BUILDDIR)/armboot.elf
# NPLL builds several variants side by side, and needs each one's binary kept apart
ARMBOOT_BIN ?= armboot.bin
TARGET_BIN = $(ARMBOOT_BIN)
OBJS = start.o main.o ipc.o vsprintf.o string.o gecko.o memory.o memory_asm.o \
	utils_asm.o utils.o powerpc.o panic.o irq.o irq_asm.o exception.o \
	exception_asm.o ldhack.o

# NAND, SD, FAT and the PPC ELF loader, and what they sit on
ifneq ($(filter -DMINI_NO_STORAGE,$(CFLAGS)),-DMINI_NO_STORAGE)
OBJS += fatfs/ff.o fatfs/ffsystem.o diskio.o sdhc.o mmc.o sdmmc.o powerpc_elf.o \
	seeprom.o crypto.o nand.o boot2.o
endif
ifneq ($(filter -DMINI_NO_PM,$(CFLAGS)),-DMINI_NO_PM)
OBJS += pm.o recovery.o
endif

include common.mk

all: $(TARGET_BIN)

$(BUILDDIR)/main.o: main.c $(BUILDDIR)/git_version.h

$(TARGET_STRIPPED): $(TARGET)
	@echo  "STRIP	$@"
	@$(STRIP) $< -o $@

$(TARGET_BIN): $(TARGET_STRIPPED) $(ELFLOADER)
	@echo  "MAKEBIN	$@"
	@$(MAKEBIN) $(ELFLOADER) $< $@

upload: $(TARGET_BIN)
	@$(WIIDEV)/bin/bootmii -a $<

$(BUILDDIR)/git_version.h: describesimple.sh
	@echo "  GITVER    $@"
	@mkdir -p $(@D)
	@echo 'const char git_version[] = "'`./describesimple.sh`'";' > $@

clean: myclean

$(ELFLOADER):
	@$(MAKE) -C elfloader BUILDDIR=$(ELFLOADER_BUILDDIR)

# elfloader's folder goes first, so common.mk's clean can remove ours
myclean:
	@$(MAKE) -C elfloader clean BUILDDIR=$(ELFLOADER_BUILDDIR)
	-rm -f $(TARGET) $(TARGET_STRIPPED) $(TARGET_BIN) $(BUILDDIR)/git_version.h git_version.h

