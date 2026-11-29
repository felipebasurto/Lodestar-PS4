# SPDX-License-Identifier: GPL-3.0-or-later
# Builds rereg.elf with the PS4 Payload SDK (the same one build.sh uses).
# On macOS with a keg-only Homebrew LLVM: LLVM_CONFIG=/opt/homebrew/opt/llvm@17/bin/llvm-config make

PS4_PAYLOAD_SDK ?= $(HOME)/ps4-payload-sdk
include $(PS4_PAYLOAD_SDK)/toolchain/orbis.mk

ELF := rereg.elf
CFLAGS := -Wall -Werror -O1

all: $(ELF)

$(ELF): main.c
	$(CC) $(CFLAGS) -o $@ $^ -lSceAppInstUtil -lSceUserService -lkernel_sys

clean:
	rm -f $(ELF)

.PHONY: all clean
