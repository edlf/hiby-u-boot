# SPDX-License-Identifier: GPL-2.0+
#
# u-boot-lzma.bin: U-Boot proper as u-boot.bin.lzma behind the stub that
# unpacks it (main.c). Built from the top Makefile after u-boot.bin, by
# board/hiby/x1600/config.mk.

# where the stub moves itself and the payload to: clear of U-Boot proper as
# unpacked at CONFIG_TEXT_BASE and of its initial stack (4 MiB)
ZBOOT_BASE := 0x80800000
# most U-Boot proper may take unpacked: 1 MiB to 3 MiB, 1 MiB below that stack
ZBOOT_MAX_SIZE := 2097152

# the plain C loops of main.c's memcpy() and memset() must stay loops
ccflags-y += -I$(srctree)/lib/lzma -fno-tree-loop-distribute-patterns
asflags-y += -I$(obj)

zboot-objs := $(addprefix $(obj)/,start.o main.o lzma.o payload.o)
targets += start.o main.o lzma.o payload.o payload.crc zboot.elf zboot.bin

always-y := zboot.bin

# gzip's trailer: the CRC32 and the size of what it packed, both little endian
quiet_cmd_payload_crc = CRC     $@
      cmd_payload_crc = \
	if [ $$(wc -c < $<) -gt $(ZBOOT_MAX_SIZE) ]; then \
		echo "$< is over $(ZBOOT_MAX_SIZE) bytes unpacked" >&2; false; \
	else \
		gzip -1 -n -c $< | tail -c 8 > $@; \
	fi

$(obj)/payload.crc: $(objtree)/u-boot.bin FORCE
	$(call if_changed,payload_crc)

$(obj)/payload.o: $(objtree)/u-boot.bin.lzma $(obj)/payload.crc

quiet_cmd_ld_zboot = LD      $@
      cmd_ld_zboot = $(LD) $(KBUILD_LDFLAGS) --gc-sections \
	--defsym=ZBOOT_BASE=$(ZBOOT_BASE) \
	--defsym=zboot_dest=$(CONFIG_TEXT_BASE) \
	-T $(srctree)/$(src)/zboot.lds -Map=$@.map -o $@ $(zboot-objs)

$(obj)/zboot.elf: $(zboot-objs) $(srctree)/$(src)/zboot.lds FORCE
	$(call if_changed,ld_zboot)

quiet_cmd_zboot_bin = OBJCOPY $@
      cmd_zboot_bin = $(OBJCOPY) -O binary $< $@

$(obj)/zboot.bin: $(obj)/zboot.elf FORCE
	$(call if_changed,zboot_bin)
