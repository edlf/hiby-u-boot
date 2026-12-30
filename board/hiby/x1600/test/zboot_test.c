// SPDX-License-Identifier: GPL-2.0+
/*
 * Test of the stub in u-boot-lzma.bin (board/hiby/x1600/zboot) in
 * qemu-mipsel: the stub's own objects, linked for addresses a user
 * process can have, are run from where U-Boot proper goes (LOAD = DEST), as
 * the SPL loads them, or from elsewhere. The
 * privileged instructions (cache, CP0) and the uncached load trap and are
 * stepped over and counted. Once the stub has moved, the first one to trap
 * where U-Boot proper goes must be the first of its start.S, and ends the
 * run: what is there is compared with u-boot.bin.
 *
 *   board/hiby/x1600/test/zboot_test.sh <build directory> <cross prefix>
 */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#define MAX	0x400000

static unsigned long dest = DEST, base = BASE, load = LOAD;
static unsigned char *want;
static long want_size;
static unsigned long cache_ops, cp0_ops, uncached;
static int moved;

static void done(unsigned long pc)
{
	/* start.S begins with "b reset", and reset with an mtc0 */
	unsigned long reset = dest + 4 + (*(short *)want << 2);
	int same = pc == reset && !memcmp((void *)dest, want, want_size);

	printf("%s: entered U-Boot, %ld bytes %s; %lu cache, %lu cp0, %lu uncached\n",
	       same ? "ok" : "FAILED", want_size, same ? "identical" : "or the entry DIFFER",
	       cache_ops, cp0_ops, uncached);
	fflush(stdout);
	_exit(!same);
}

static void trap(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;
	unsigned long pc = uc->uc_mcontext.pc;
	unsigned int insn;

	if (pc >= base && pc < base + MAX)
		moved = 1;
	else if (moved && pc >= dest && pc < dest + MAX)
		done(pc);
	insn = *(unsigned int *)pc;
	if (sig == SIGILL && insn >> 26 == 0x2f)
		cache_ops++;
	else if (sig == SIGILL && insn >> 26 == 0x10)
		cp0_ops++;
	else if (sig != SIGILL && insn >> 26 == 0x23 && !(insn >> 16 & 31))
		uncached++;	/* lw $0 */
	else {
		printf("FAILED: signal %d at %08lx, insn %08x, address %p\n",
		       sig, pc, insn, si->si_addr);
		fflush(stdout);
		_exit(1);
	}
	uc->uc_mcontext.pc = pc + 4;
}

static void hung(int sig)
{
	static const char msg[] = "hung without starting U-Boot\n";

	write(1, msg, sizeof(msg) - 1);
	_exit(2);
}

static void *map(unsigned long addr, int prot)
{
	void *p = mmap((void *)addr, MAX, prot,
		       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);

	if (p != (void *)addr) {
		perror("mmap");
		exit(3);
	}
	return p;
}

static long load_file(const char *name, void *to, long max)
{
	FILE *f = fopen(name, "rb");
	long n = f ? fread(to, 1, max, f) : -1;

	if (n <= 0 || n == max) {
		fprintf(stderr, "cannot read %s\n", name);
		exit(3);
	}
	fclose(f);
	return n;
}

/* zboot_test <zboot.bin> <u-boot.bin> [offset of a byte to damage] */
int main(int argc, char **argv)
{
	static unsigned char altstack[65536];
	stack_t ss = { .ss_sp = altstack, .ss_size = sizeof(altstack) };
	struct sigaction sa = { .sa_sigaction = trap,
				.sa_flags = SA_SIGINFO | SA_ONSTACK };
	const int rwx = PROT_READ | PROT_WRITE | PROT_EXEC;

	/* memory holds garbage, as DRAM does */
	memset(map(dest, rwx), 0xa5, MAX);
	memset(map(base, rwx), 0x5a, MAX);
	if (load != dest)
		map(load, rwx);
	memset((void *)load, 0xff, 0x79800);
	want = malloc(MAX);
	want_size = load_file(argv[2], want, MAX);
	load_file(argv[1], (void *)load, 0x79800);
	if (argc > 3)
		((unsigned char *)load)[strtoul(argv[3], NULL, 0)] ^= 0x10;

	sigaltstack(&ss, NULL);
	sigaction(SIGILL, &sa, NULL);
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	signal(SIGALRM, hung);
	alarm(6);
	((void (*)(void))load)();
	return 1;
}
