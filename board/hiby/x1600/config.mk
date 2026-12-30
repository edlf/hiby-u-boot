# SPDX-License-Identifier: GPL-2.0+

ifndef CONFIG_XPL_BUILD
ifdef CONFIG_HIBY_UBOOT_LZMA
INPUTS-y += u-boot-lzma.bin

# u-boot.bin packed, behind the stub that unpacks it: goes where u-boot.bin
# does (board/hiby/x1600/zboot/main.c)
u-boot-lzma.bin: u-boot.bin u-boot.bin.lzma FORCE
	$(Q)$(MAKE) $(build)=board/hiby/x1600/zboot
	$(call cmd,zboot_copy)

quiet_cmd_zboot_copy = COPY    $@
      cmd_zboot_copy = cp board/hiby/x1600/zboot/zboot.bin $@
endif
endif
