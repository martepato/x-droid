// SPDX-License-Identifier: MIT
/*
 * gfx-power: switch the A11's GFX power domain on or off, nothing else.
 *
 *   gfx-power on | off | show
 *
 * The GFX domain (PMGR device 124, power-state register 0x232080338) holds
 * the GPU's Fender and its coprocessor. It is an ordinary PMGR domain, which
 * the main CPU may switch, but on our phone nothing in the phase 1 kernel
 * claims it and it is off at boot (docs/GPU.md). This does exactly what the
 * kernel's pmgr-pwrstate driver does for a domain (apple_pmgr_ps_set()): set
 * the target state, wait for the actual state, then set auto-enable on the
 * way up. The address is fixed in the code on purpose; there is no general
 * write tool.
 *
 * The GPU's own gates (GFX-KF 149, GFX-SGX 148, GFX-BUSY 123) are not
 * touched: they have no register and belong to the PMP.
 *
 * Freestanding: raw aarch64 Linux syscalls, no libc, static.
 */

#define PROG "gfx-power"
#include "sys.h"

#define PS_GFX		0x232080338UL

/* drivers/pmdomain/apple/pmgr-pwrstate.c */
#define AUTO_ENABLE	(1u << 28)
#define WAS_CLKGATED	(1u << 9)
#define WAS_PWRGATED	(1u << 8)
#define FLAGS		(WAS_CLKGATED | WAS_PWRGATED)
#define ACTUAL(r)	(((r) >> 4) & 0xf)
#define TARGET		0xfu
#define PS_ACTIVE	0xf
#define PS_PWRGATE	0x0
/* The kernel allows 100 us; userspace sleeps are coarse, so allow 100 ms. */
#define POLL_STEP_US	1000
#define POLL_STEPS	100

static void show(const char *label, u32 reg)
{
	char v[12];

	hex(v, reg, 8);
	out(1, label);
	out(1, v);
	out(1, "\n");
}

static void run(int argc, char **argv)
{
	volatile u32 *ps;
	long map_base;
	u64 map_len;
	u32 reg, state;
	int on, i;

	if (argc != 2 || !(seq(argv[1], "on") || seq(argv[1], "off") || seq(argv[1], "show")))
		fail("usage: gfx-power on|off|show");

	ps = map_phys(PS_GFX, 4, !seq(argv[1], "show"), &map_base, &map_len);
	reg = *ps;
	show("GFX before: ", reg);
	if (seq(argv[1], "show"))
		return;

	on = seq(argv[1], "on");
	state = on ? PS_ACTIVE : PS_PWRGATE;
	reg &= ~(AUTO_ENABLE | FLAGS | TARGET);
	reg |= state;
	*ps = reg;

	for (i = 0; i < POLL_STEPS; i++) {
		reg = *ps;
		if (ACTUAL(reg) == state)
			break;
		sleep_us(POLL_STEP_US);
	}
	if (ACTUAL(reg) != state) {
		show("GFX after:  ", reg);
		fail("the domain did not reach the requested state");
	}
	if (on) {
		reg &= ~FLAGS;
		reg |= AUTO_ENABLE;
		*ps = reg;
		reg = *ps;
	}
	show("GFX after:  ", reg);
	sys6(SYS_munmap, map_base, (long)map_len, 0, 0, 0, 0);
}

ENTRY(run);
