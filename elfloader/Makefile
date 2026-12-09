include ../starlet.mk

# position independent, and not SRAM-bound: keep it ARM, so there are no ARM/Thumb veneers to relocate
CFLAGS += -fpic -marm
LDSCRIPT = stub.ld
LIBS = -lgcc

TARGET = $(BUILDDIR)/elfloader.elf
TARGET_BIN = $(BUILDDIR)/elfloader.bin
OBJS = start.o stub.o string.o utils.o

include ../common.mk

all: $(TARGET_BIN)

$(TARGET_BIN): $(TARGET)
	@echo  "  OBJCPY    $@"
	@$(OBJCOPY) -O binary $< $@

clean: myclean

myclean:
	-rm -f $(TARGET_BIN)

