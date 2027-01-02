# SPDX-License-Identifier: GPL-2.0+

ifdef CONFIG_XPL_BUILD
# the SPL's boot policy; the rest of the SPL is SoC code
obj-y := spl.o
else
obj-y := blrecovery.o board.o fastboot.o parts.o player.o screen.o \
	sdboot.o sdboot_cmdline.o upt.o
obj-$(CONFIG_HIBY_NO_RECOVERY) += update.o
endif
