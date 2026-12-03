# wosdbg: the WarpOS debug agent library and its test programs.
#
#   make            -> build/libwosdbg.a, build/spike.wos, build/crashtest.wos
#   make CPU=604e
#   make clean
#
# Toolchain and flags come from warpos/Makefile.wos.gcc.common (the
# amiga-wos-build skill's file): ppc-amigaos-gcc + the MOS2WOS SDK, a
# relocatable link, elf2warpos on the host.
CPU ?= 603e
include warpos/Makefile.wos.gcc.common

OBJDIR := build
OBJCOPY := $(WOS_CROSS)objcopy
HOSTCC ?= cc
ELF2WARPOS := $(OBJDIR)/host/elf2warpos
WOS_STACK ?= 262144

WOS_CPPFLAGS_USED := $(subst -isystem $(WOS_SDK_ROOT)/include/sdl,,$(WOS_CPPFLAGS))
OPT_FLAGS ?= -O1 -g
CFLAGS := $(WOS_ARCH_CFLAGS) -fsigned-char -fno-common -msdata=none -G0 \
	-fno-strict-aliasing -MMD -MP $(OPT_FLAGS) -D__WARPOS__ -Iwosdbg \
	-Iwarpos $(WOS_CPPFLAGS_USED) -std=gnu99 -Wall -Wextra

LIB_SRCS := wosdbg/wosdbg_core.c wosdbg/wosdbg_crashlog.c \
	wosdbg/wosdbg_rsp.c wosdbg/wosdbg_io.c wosdbg/wosdbg_asm.S
LIB_OBJS := $(addprefix $(OBJDIR)/,$(addsuffix .o,$(basename $(LIB_SRCS))))
LIB := $(OBJDIR)/libwosdbg.a

TESTS := spike crashtest iotest pairppc
TEST_EXES := $(addprefix $(OBJDIR)/,$(addsuffix .wos,$(TESTS)))

.DEFAULT_GOAL := all
.PHONY: all clean m68k
all: $(LIB) $(TEST_EXES) m68k

# ---- dbg68k: the 68k agent (m68k-amigaos-gcc, libnix) ------------------
M68K_PREFIX ?= /opt/amiga/bin/m68k-amigaos-
M68K_CC := $(M68K_PREFIX)gcc
M68K_AR := $(M68K_PREFIX)ar
M68K_DIR := $(OBJDIR)/m68k
# -g: gdb reads the STABS straight from the (unstripped) hunk executable.
M68K_CFLAGS := -m68020 -O1 -g -noixemul -ffreestanding -fno-builtin \
	-fomit-frame-pointer -Wall -Wextra -Idbg68k
M68K_LIB_SRCS := dbg68k/dbg68k_core.c dbg68k/dbg68k_rsp.c \
	dbg68k/dbg68k_io.c dbg68k/dbg68k_crashlog.c dbg68k/dbg68k_asm.S
M68K_LIB_OBJS := $(addprefix $(M68K_DIR)/,$(addsuffix .o,$(basename $(notdir $(M68K_LIB_SRCS)))))
M68K_LIB := $(M68K_DIR)/libdbg68k.a
M68K_TESTS := $(M68K_DIR)/test68k.exe $(M68K_DIR)/pair68k.exe

m68k: $(M68K_LIB) $(M68K_TESTS)

$(M68K_DIR)/%.o: dbg68k/%.c dbg68k/dbg68k.h dbg68k/dbg68k_int.h
	@mkdir -p $(dir $@)
	$(M68K_CC) $(M68K_CFLAGS) -c $< -o $@

$(M68K_DIR)/%.o: dbg68k/%.S
	@mkdir -p $(dir $@)
	$(M68K_CC) $(M68K_CFLAGS) -c $< -o $@

$(M68K_LIB): $(M68K_LIB_OBJS)
	@rm -f $@
	$(M68K_AR) rcs $@ $^

# The program itself keeps frame pointers: gdb then unwinds every frame.
$(M68K_DIR)/%.exe: tests68k/%.c $(M68K_LIB)
	$(M68K_CC) -m68020 -O1 -g -noixemul -fno-omit-frame-pointer -Wall -Idbg68k \
		$< -o $@ -L$(M68K_DIR) -ldbg68k

$(ELF2WARPOS): warpos/elf2warpos/elf2warpos.c warpos/elf2warpos/stub.inc
	@mkdir -p $(dir $@)
	$(HOSTCC) -O2 -Wall -std=c99 -o $@ $<

$(OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJS)
	@rm -f $@
	$(AR) rcs $@ $^

# The debug ELF keeps DWARF for the host (gdb, addr2line); the exe is made
# from a copy without it.
$(OBJDIR)/%.debug.elf: $(OBJDIR)/tests/%.o $(LIB) $(WOS_ETREL_LDSCRIPT)
	$(LD) $(WOS_LINK_FLAGS) $(WOS_LIBRARY_DIRS) -o $@ \
		$(WOS_STARTFILE) $< $(LIB) $(WOS_RUNTIME_LIBS) $(WOS_ENDFILE)

$(OBJDIR)/%.warpelf: $(OBJDIR)/%.debug.elf
	$(OBJCOPY) --strip-debug $< $@
	$(call WOS_VALIDATE_ETREL,$@)

$(OBJDIR)/%.wos: $(OBJDIR)/%.warpelf $(ELF2WARPOS)
	$(ELF2WARPOS) --stack $(WOS_STACK) $< $@
	@chmod +x $@

.PRECIOUS: $(OBJDIR)/%.debug.elf $(OBJDIR)/%.warpelf
.DELETE_ON_ERROR:

clean:
	rm -rf $(OBJDIR)

-include $(LIB_OBJS:.o=.d)

# Remake wosdbg/wosdbg_raw68k.inc from its source (needs the 68k binutils).
M68K_PREFIX ?= /opt/amiga/bin/m68k-amigaos-
.PHONY: raw68k
raw68k:
	@mkdir -p $(OBJDIR)/host
	$(M68K_PREFIX)as -m68020 --register-prefix-optional wosdbg/wosdbg_raw68k.s -o $(OBJDIR)/host/raw68k.o
	$(M68K_PREFIX)objcopy -O binary -j .text $(OBJDIR)/host/raw68k.o $(OBJDIR)/host/raw68k.bin
	@{ echo "/* Generated from wosdbg_raw68k.s (make raw68k): do not edit. */"; \
	   od -An -v -tx1 $(OBJDIR)/host/raw68k.bin | sed -e 's/^ *//' -e 's/\([0-9a-f][0-9a-f]\)/0x\1,/g' -e 's/^/\t/' -e 's/, *$$/,/'; } \
	   > wosdbg/wosdbg_raw68k.inc
