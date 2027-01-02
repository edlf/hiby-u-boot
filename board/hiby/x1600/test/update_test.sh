#!/bin/sh
# SPDX-License-Identifier: GPL-2.0+
#
# Builds and runs update_test.c on the host, see there:
#
#   update_test.sh [PACKAGE.upt...]
#
# Makes its own packages (genisoimage); each real one of an R1 given is
# installed too. The cases run at the same time.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
top=$here/../../../..
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# every header the code names, but its own, is update_mock.h
mkdir "$tmp/inc"
for h in command compiler cyclic dm/ofnode fastboot fs image malloc mapmem \
	mtd vsprintf watchdog linux/compiler linux/ctype linux/err \
	linux/kernel linux/mtd/mtd linux/sizes linux/string linux/types; do
	mkdir -p "$(dirname "$tmp/inc/$h")"
	echo "#include \"$here/update_mock.h\"" >"$tmp/inc/$h.h"
done
mkdir "$tmp/inc/u-boot"
sed 's/^#include <linux.kconfig.h>//' "$top/include/u-boot/md5.h" \
	>"$tmp/inc/u-boot/md5.h"
cp "$top/include/fb_mtd.h" "$tmp/inc/"

"${CC:-cc}" -g -O1 -fsanitize=address,undefined -fno-sanitize=alignment \
	-Wall -Wno-format -Wno-unused-function -Wno-pointer-sign \
	-include "$here/update_mock.h" -I"$tmp/inc" \
	"$here/update_test.c" "$here/../update.c" "$here/../upt.c" \
	"$top/drivers/fastboot/fb_mtd.c" "$top/lib/md5.c" -o "$tmp/update_test"

python3 - "$tmp" <<'EOF'
import hashlib, os, random, shutil, subprocess, sys
tmp, C = sys.argv[1], 512 * 1024
md5 = lambda b: hashlib.md5(b).hexdigest()
rnd = random.Random(1)

def package(name, kernel, rootfs, spoil=None):
    d = f"{tmp}/{name}.d/ota_v0"
    os.makedirs(d)
    upd = ""
    for img, data in (("xImage", kernel), ("rootfs.squashfs", rootfs)):
        upd += f"img_name={img}\nimg_size={len(data)}\nimg_md5={md5(data)}\n\n"
        chunks = [data[i:i + C] for i in range(0, len(data), C)]
        if spoil == "whole" and img != "xImage":
            chunks[1], chunks[2] = chunks[2], chunks[1]  # each fine itself
        prev = md5(data)
        sums = []
        for i, c in enumerate(chunks):
            out = c
            if spoil == "chunk" and img != "xImage" and i == 2:
                out = bytes([c[0] ^ 1]) + c[1:]
            if not (spoil == "missing" and img != "xImage" and i == 1):
                open(f"{d}/{img}.{i:04d}.{prev}", "wb").write(out)
            prev = md5(c)
            sums.append(prev)
        open(f"{d}/ota_md5_{img}.{md5(data)}", "w").write("\n".join(sums) + "\n")
    open(f"{d}/ota_update.in", "w").write(upd)
    open(f"{d}/ota_compatibility.in", "w").write("compatibility=hiby_r1_x\n")
    subprocess.run(["genisoimage", "-quiet", "-J", "-joliet-long", "-o",
                    f"{tmp}/{name}.upt", f"{tmp}/{name}.d"], check=True,
                   stderr=subprocess.DEVNULL)
    shutil.rmtree(f"{tmp}/{name}.d")
    open(f"{tmp}/{name}.kernel", "wb").write(kernel)
    open(f"{tmp}/{name}.rootfs", "wb").write(rootfs)

uimage = lambda n: b"\x27\x05\x19\x56" + rnd.randbytes(n - 4)
squash = lambda n: b"hsqs" + rnd.randbytes(n - 4)
k, r = uimage(300001), squash(3 * C + 12345)
package("small", k, r)
package("exact", uimage(2 * C), squash(4 * C))       # whole chunks and pages
package("large", uimage(3500000), squash(72 << 20))  # more than the RAM
package("badchunk", k, r, "chunk")
package("missing", k, r, "missing")
package("whole", k, r, "whole")
package("nokernel", b"\0" + k[1:], r)
package("nosquash", k, b"x" + r[1:])
open(f"{tmp}/cut.upt", "wb").write(open(f"{tmp}/small.upt", "rb").read()[:1 << 20])
open(f"{tmp}/junk.upt", "wb").write(rnd.randbytes(1 << 20))
EOF

n=0
# run NAME PACKAGE KERNEL ROOTFS CASE, in the background
run() {
	n=$((n + 1))
	# a power cut leaves what was allocated
	leaks=1
	case $5 in power*) leaks=0 ;; esac
	{
		if ASAN_OPTIONS=detect_leaks=$leaks "$tmp/update_test" "$2" "$3" "$4" "$5" >"$tmp/out$n" 2>&1; then
			echo "ok: $1: $(grep -v '^update:\|^fastboot:\|^upt:' "$tmp/out$n" | tr '\n' ' ')"
		else
			echo "FAILED: $1"; tail -15 "$tmp/out$n"; : >"$tmp/failed"
		fi
	} &
}
own() { run "$1 $2" "$tmp/$1.upt" "$tmp/$1.kernel" "$tmp/$1.rootfs" "$2"; }
bad() { run "$1: $2" "$tmp/$1.upt" - "$2" bad; }

own small install; own exact install; own large install
own small choices; own small flash; own small card
for i in 0 1 2 3; do own small power$i; own exact power$i; done
bad badchunk "Checksum error"; bad whole "Checksum error"
bad missing "Bad .upt file"; bad nosquash "Bad .upt file"
bad nokernel "Bad kernel"; bad junk "Bad .upt file"
bad cut "Card read error"
for p in "$@"; do
	d=$tmp/$(basename "$p").x
	mkdir "$d"
	python3 - "$p" "$d" <<'EOF'
import subprocess, sys
p, d = sys.argv[1:]
run = lambda *a: subprocess.run(["isoinfo", "-J", "-i", p, *a], check=True,
                                capture_output=True).stdout
names = run("-f").decode().split("\n")
for img in "xImage", "rootfs.squashfs":
    with open(f"{d}/{img}", "wb") as f:
        for n in sorted(x for x in names if f"/{img}." in x):
            f.write(run("-x", n))
EOF
	run "$(basename "$p")" "$p" "$d/xImage" "$d/rootfs.squashfs" install
done
wait
[ ! -e "$tmp/failed" ] || { echo "FAILED"; exit 1; }
echo "all passed"
