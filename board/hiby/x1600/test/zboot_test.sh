#!/bin/sh
# SPDX-License-Identifier: GPL-2.0+
#
# Runs the stub of u-boot-lzma.bin in qemu-mipsel, see zboot_test.c:
#
#   zboot_test.sh <U-Boot build directory> <cross prefix>
#
# The prefix must be of a compiler with a C library (for the test program).
set -eu
build=$1 cross=$2
here=$(cd "$(dirname "$0")" && pwd)
obj=$build/board/hiby/x1600/zboot
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail=0

# the stub's objects as they are in u-boot-lzma.bin, at other addresses
# (as far apart as the real ones)
base=0x10800000 dest=0x10100000
"${cross}ld" -m elf32ltsmip -G 0 -static -n -nostdlib --gc-sections \
	--defsym=ZBOOT_BASE=$base --defsym=zboot_dest=$dest \
	-T "$here/../zboot/zboot.lds" -o "$tmp/zboot.elf" \
	"$obj/start.o" "$obj/main.o" "$obj/lzma.o" "$obj/payload.o"
"${cross}objcopy" -O binary "$tmp/zboot.elf" "$tmp/zboot.bin"
size=$(wc -c <"$tmp/zboot.bin")
[ "$size" = "$(wc -c <"$build/u-boot-lzma.bin")" ] || {
	echo "FAILED: not the size of u-boot-lzma.bin"; exit 1; }

for load in $dest 0x11000000; do
	"${cross}gcc" -O1 -Wall -static -DBASE=$base -DDEST=$dest -DLOAD=$load \
		"$here/zboot_test.c" -o "$tmp/test-$load"
	printf 'loaded at %s: ' $load
	qemu-mipsel "$tmp/test-$load" "$tmp/zboot.bin" "$build/u-boot.bin" || fail=1
done

# a damaged payload must not be started: one bit, in several places
for part in 4 6 8 9; do
	off=$((size * part / 10))
	printf 'bit flipped at %d: ' $off
	ret=0
	qemu-mipsel "$tmp/test-$dest" "$tmp/zboot.bin" "$build/u-boot.bin" $off || ret=$?
	[ $ret = 2 ] || fail=1
done
[ $fail = 0 ] && echo "all as expected" || { echo "FAILED"; exit 1; }
