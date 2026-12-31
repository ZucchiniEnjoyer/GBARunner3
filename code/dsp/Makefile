WONDERFUL_TOOLCHAIN ?= /opt/wonderful
BLOCKSDS            ?= $(WONDERFUL_TOOLCHAIN)/thirdparty/blocksds/core
LLVM_TEAK_PATH      ?= $(WONDERFUL_TOOLCHAIN)/toolchain/llvm-teak/bin/
TEAKTOOL            ?= $(BLOCKSDS)/tools/teaktool/teaktool

CC                  := $(LLVM_TEAK_PATH)clang
LD                  := $(LLVM_TEAK_PATH)ld.lld
OBJDUMP             := $(LLVM_TEAK_PATH)llvm-objdump

TARGET              := gba_audio_dsp
BUILDDIR            := build
ELF                 := $(BUILDDIR)/$(TARGET).elf
TLF                 := $(BUILDDIR)/$(TARGET).tlf
MAP                 := $(BUILDDIR)/$(TARGET).map

INCLUDES            := -Isrc -I../core/common

ARCH                := --target=teak -march=teak
COMMON_FLAGS        := $(ARCH) -DTEAK $(INCLUDES) -integrated-as -nostdlib -ffreestanding -fno-builtin
ASFLAGS             := -x assembler-with-cpp $(COMMON_FLAGS)
CFLAGS              := -std=gnu17 -Wall -O2 $(COMMON_FLAGS)
LDFLAGS             := -nostdlib -T linker.x -Map $(MAP)

SOURCES_S           := \
	src/crt0.s \
	src/teak/cpu_asm.s \
	src/gbaTimer_asm.s

SOURCES_C           := \
	src/main.c \
	src/ipc.c \
	src/gbaAudio.c \
	src/gbaTimer.c \
	src/dmgAudio.c \
	src/teak/icu.c \
	src/teak/apbp.c \
	src/teak/btdmp.c \
	src/teak/dma.c \
	src/dmg/dmgEnvelope.c \
	src/dmg/dmgSweep.c

OBJS                := \
	$(addprefix $(BUILDDIR)/,$(SOURCES_S:.s=.s.o)) \
	$(addprefix $(BUILDDIR)/,$(SOURCES_C:.c=.c.o))

DEPS                := $(OBJS:.o=.d)

.PHONY: all clean dump

all: $(TLF)

$(TLF): $(ELF)
	@echo "  TEAKTOOL $@"
	@$(TEAKTOOL) -i $< -o $@

$(ELF): $(OBJS) linker.x
	@echo "  LD.TEAK $@"
	@$(LD) -o $@ $(OBJS) $(LDFLAGS)

$(BUILDDIR)/%.s.o: %.s
	@echo "  AS.TEAK $<"
	@mkdir -p $(@D)
	@$(CC) $(ASFLAGS) -MMD -MP -c -o $@ $<

$(BUILDDIR)/%.c.o: %.c
	@echo "  CC.TEAK $<"
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

dump: $(ELF)
	@$(OBJDUMP) -h -S $< > $(BUILDDIR)/$(TARGET).dump

clean:
	@rm -rf $(BUILDDIR)

-include $(DEPS)
