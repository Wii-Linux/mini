/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	power management - suspend (yellow LED / idle) and clock management support

Copyright (C) 2026 		Techflash

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include <string.h>
#include "types.h"
#include "utils.h"
#include "hollywood.h"
#include "gpio.h"
#include "gecko.h"
#include "powerpc.h"
#include "pm.h"
#include "irq.h"
#include "memory.h"
#include "recovery.h"
#include "panic.h"

#ifndef BIT
#define BIT(n) (1u << (n))
#endif

#define IDLE_RESETS		0x018F3FCF

/* HW_IFPOWER (ACRCLKGATE) while idle; differs from what STM does in bit1, which kills MEM1 */
#define IDLE_IFPOWER		(0x003ec5ed | BIT(1))

/* HW_IOPWRCTRL bits; differs from what STM does in bit2/3, which kills MEM1 */
#define IDLE_IOPWR_CLR		(0x1 | 0x2 | 0x400 | 0x800)
#define IOPWR_ALL		0x0fffffff

/* what is held in reset / gated while the clock is switched */
struct pm_gating {
	u32 resets;		/* HW_RESETS */
	u32 ifpower;		/* HW_IFPOWER */
	u32 iopwr_clr;		/* HW_IOPWRCTRL bits cleared */
};

static const struct pm_gating idle_gating = {
	.resets = IDLE_RESETS,
	.ifpower = IDLE_IFPOWER,
	.iopwr_clr = IDLE_IOPWR_CLR,
};

/*
 * SYSPLL reference/feedback/clk_0 divider, and the feedback fraction in PLLSYSEXT, these only
 * take effect through a SYSPLL reset
 */
static u32 curPLLSYS = 0;
static u32 curPLLSYSEXT = 0;

/*
 * How long Broadway was held during a live clock switch, which it can't tell itself because
 * its timebase stops.  HW_TIMER runs at curSysClk / TIMER_DIVISOR, so this is only as good as
 * the clock model, and the clock changes somewhere inside each stretch between two
 * recalc_clocks(): use the faster of the two, which can only make the time come out short.
 */
static int lost_active;
static u32 lost_timer, lost_clk_max, lost_us;

static void lost_account(void)
{
	u32 now, ticks, khz;

	if (!lost_active)
		return;

	if (curSysClk > lost_clk_max)
		lost_clk_max = curSysClk;
	now = read32(HW_TIMER);
	ticks = now - lost_timer;
	/* timer ticks per millisecond, rounded up */
	khz = (lost_clk_max / TIMER_DIVISOR + 999) / 1000;
	lost_us += (ticks / khz) * 1000 + ((ticks % khz) * 1000) / khz;
	lost_timer = now;
	lost_clk_max = curSysClk;
}

#define BLINK_MS		250

#define POWER_DEBOUNCE_US	20000

static u32 suspend_count;
u32 suspend_usb_src;

static void led(int on)
{
	if (on)
		set32(HW_GPIO1OUT, GP_SLOTLED);
	else
		clear32(HW_GPIO1OUT, GP_SLOTLED);
}

#ifndef NDEBUG
#define DBG(...)	gecko_printf(__VA_ARGS__)
#else
#define DBG(...)	do { } while (0)
#endif

#define STOCK_KHZ 243000

#define SYS_CLK_SRC_DSKPLL 0
#define SYS_CLK_SRC_FXCLK  1

#define DSKPLL_SRC_NONE      -1
#define DSKPLL_SRC_SYSPLL    0
#define DSKPLL_SRC_SYSPLLEXT 1

/* from Rairii's WiiOverclock repo */
#define EXT_CLK 27000000ull
#define CALC_CLK_HW(ref, fb, div) ((u32)(EXT_CLK * ((((fb) + 1) * 2) / ((ref) + 1))  / (div)))
#define CALC_CLK_BW(ref, fb, div) ((u32)(EXT_CLK * ((fb)) / ((ref)+1) / ((div)/2) / 0x10000))


/* this is not fully accurate but it is cheap */
static void recalc_clocks(void)
{
	u32 clocks, resets, pllsys, pllsysext, major, syspllRef, syspllFb, syspllDiv, syspllExtDiv, dskpllDiv, div;
	int bollywood, sysClkSrc, dskpllSrc;

	resets = read32(HW_RESETS);
	clocks = read32(HW_CLOCKS);
	pllsys = read32(HW_PLLSYS); /* defaults to 243MHz, drives main clock */
	pllsysext = read32(HW_PLLSYSEXT); /* defaults to 162MHz, drives FXCLK */
	major = (read32(HW_VERSION) >> 4) & 0xf;
	bollywood = major >= 2;

	/* determine sources */
	sysClkSrc = ((clocks & HW_CLOCKS_FX) == HW_CLOCKS_FX) ? SYS_CLK_SRC_FXCLK : SYS_CLK_SRC_DSKPLL;
	dskpllSrc = ((clocks & HW_CLOCKS_SPEED) == HW_CLOCKS_SPEED) ? DSKPLL_SRC_SYSPLLEXT : DSKPLL_SRC_SYSPLL;

	/* extract register values */
	syspllRef = (curPLLSYS >> 0) & 0x3f;
	syspllFb = (curPLLSYS >> 6) & 0xfff;
	syspllDiv = (curPLLSYS >> 18) & 0x1ff;
	/*
	 * unlike the reference/feedback/clk_0 divider, the FX divider takes effect live once FX is
	 * selected
	 */
	syspllExtDiv = pllsysext & 0x1ff;

	/* determine dskpll info based on source */
	dskpllDiv = (dskpllSrc == DSKPLL_SRC_SYSPLL) ? syspllDiv : syspllExtDiv;

	/* determine active sysclk info based on source */

	/* if SYSPLL is in reset or bypassed, both clock outputs (clk_0/clk_1) become the external clock directly */
	if (!(resets & HW_RESETS_RSTB_SYSPLL) || (pllsys & (1u << 28))) {
		dskpllSrc = DSKPLL_SRC_NONE;
		curSysClk = EXT_CLK;
		div = 0;
		goto out;
	}
	else
		div = (sysClkSrc == SYS_CLK_SRC_FXCLK) ? syspllExtDiv : dskpllDiv;

	/*
	 * Bollywood's feedback is fixed point; the integer part is PLLSYS CLKF, the fraction is
	 * PLLSYSEXT[22:9]
	 */
	curSysClk = bollywood ? CALC_CLK_BW(syspllRef, (syspllFb << 16) | (((curPLLSYSEXT >> 9) & 0x3fff) << 1), div)
			      : CALC_CLK_HW(syspllRef, syspllFb, div);

out:
	DBG("new sysclk is %uMHz (sysClkSrc=%d, dskpllSrc=%d, div=%u)\n", curSysClk / MHZ, sysClkSrc, dskpllSrc, div);
	lost_account();
}

#ifndef NDEBUG
/*
 * Debug check that memory really did come through untouched: checksum MEM1
 * and the part of MEM2 below MINI's own area in 1 MB blocks, before and after
 */
#define MEM1_BLOCKS	24
#define MEM2_BASE	0x10000000
#define MEM2_MAXBLOCKS	64
#define SUM_BLOCKS	(MEM1_BLOCKS + MEM2_MAXBLOCKS)
extern char __mem2_area_start[];
static u32 sums[SUM_BLOCKS];

static u32 mem2_blocks(void)
{
	u32 n = ((u32)__mem2_area_start - MEM2_BASE) >> 20;

	return n > MEM2_MAXBLOCKS ? MEM2_MAXBLOCKS : n;
}

static u32 *block_addr(u32 b)
{
	u32 a = b < MEM1_BLOCKS ? b << 20 : MEM2_BASE + ((b - MEM1_BLOCKS) << 20);

	__asm__("" : "+r"(a));		/* physical 0 as a pointer the compiler can't see through */
	return (u32 *)a;
}

static void mem_sums(u32 *out)
{
	u32 b, i, n = MEM1_BLOCKS + mem2_blocks();

	for (b = 0; b < n; b++) {
		const vu32 *p = block_addr(b);
		u32 h = 0;

		dc_invalidaterange((void *)p, 0x100000);
		for (i = 0; i < 0x100000 / 4; i++)
			h = ((h << 5) | (h >> 27)) ^ p[i];
		out[b] = h;
	}
}

static void mem_report(void)
{
	u32 now[SUM_BLOCKS], b, n = MEM1_BLOCKS + mem2_blocks(), bad1 = 0, bad2 = 0;

	mem_sums(now);
	for (b = 0; b < n; b++) {
		if (now[b] == sums[b])
			continue;
		if (b < MEM1_BLOCKS)
			bad1 |= 1u << b;
		else
			bad2++;
	}
	if (bad1 || bad2)
		DBG("suspend: memory CHANGED: MEM1 blocks %06x, %u MEM2 blocks of %u\n", bad1, bad2, mem2_blocks());
	else
		DBG("suspend: MEM1 and MEM2 (%u MB) intact\n", mem2_blocks());
}
#endif

#define SHA_CMD_EXEC		(1u << 31)
/* the block count field is 10 bits of [blocks - 1] */
#define SHA_MAX_BYTES		(1024 * 64)
#define SHA_TIMEOUT_MS		100

static void sha_wait(void)
{
	u32 start = read32(HW_TIMER);

	while (read32(SHA_CMD) & SHA_CMD_EXEC) {
		if (read32(HW_TIMER) - start >= SHA_TIMEOUT_MS * TIMER_TICKS_PER_MS) {
			gecko_printf("suspend: SHA-1 engine timed out\n");
			panic2(0, PANIC_MEM1VERIFY);
		}
	}
}

/* SHA-1 of all of MEM1 as it is in memory; Broadway must be halted */
static void mem1_hash(u32 h[5])
{
	u32 addr, i;

	/* Broadway may have left the engine busy */
	sha_wait();
	write32(SHA_CMD, 0);
	sha_wait();

	write32(SHA_H0, 0x67452301);
	write32(SHA_H1, 0xefcdab89);
	write32(SHA_H2, 0x98badcfe);
	write32(SHA_H3, 0x10325476);
	write32(SHA_H4, 0xc3d2e1f0);

	ahb_flush_to(AHB_SHA1);

	for (addr = 0; addr < PM_MEM1_BYTES; addr += SHA_MAX_BYTES) {
		write32(SHA_SRC, addr);
		write32(SHA_CMD, SHA_CMD_EXEC | (SHA_MAX_BYTES / 64 - 1));
		sha_wait();
	}

	/* no padding: this is only ever compared with itself */
	for (i = 0; i < 5; i++)
		h[i] = read32(SHA_H0 + i * 4);
}

/*
 * Idle clock: put FXCLK (clk_1) at 81MHz and run the system off it
 *
 * TODO: the math suggests you can go lower, but 81MHz is what STM does
 */
static u32 saved_extdiv;
/* the one from before any live switch */
static u32 stock_extdiv;
/* FX divider (PLLSYSEXT[8:0]) while idle; for Bollywood, multiply by 2 for Hollywood */
static u32 idle_fxdiv = PM_IDLE_DIV_81MHZ;
/* whether to change the FX divider at all; without a MEM1 map that is unsafe */
static int change_fxdiv;
u32 suspend_fixed, suspend_uncorrectable;
u32 suspend_lost_us, suspend_sysclk;

static u16 stock_refresh;
/* refresh to run at once the clock has been changed for good, 0 = the stock one */
static u16 live_refresh;
/* going back to the stock clock from a live switch: what the first leg saved is still stock */
static int clk_back;
/* going from one live clock to another one */
static int clk_hop;
/* the FX divider that a live switch left the system on, 0 = the stock clock */
static u32 live_fxdiv;

/* the system clock that the FX divider gives */
static u32 khz_for(u32 fxdiv)
{
	u32 khz;

	switch (fxdiv) {
	case PM_IDLE_DIV_194MHZ: khz = 194400; break;
	case PM_IDLE_DIV_162MHZ: khz = 162000; break;
	case PM_IDLE_DIV_138MHZ: khz = 138857; break;
	case PM_IDLE_DIV_121MHZ: khz = 121500; break;
	case PM_IDLE_DIV_97MHZ: khz = 97200; break;
	case PM_IDLE_DIV_81MHZ: khz = 81000; break;
	case PM_IDLE_DIV_54MHZ: khz = 54000; break;
	default: return 0;
	}

	return khz;
}

/* ATI's formula from boot1, ((4016 * MHz) / 10000) - 1 */
static u16 refresh_for(u32 fxdiv)
{
	u32 khz = khz_for(fxdiv);

	/* has to be even so MEM1 doesn't miss its refreshes during a hop */
	return khz ? (u16)(((4016 * khz) / 10000000 - 1) & ~1) : 0;
}

/*
 * SI runs off of the system clock, scale its divider along with it, or else controllers
 * stop working properly.  live_fxdiv must still be the old clock.
 */
static u32 stock_siclkdiv;
static void si_set_clock(u32 fxdiv)
{
	if (!live_fxdiv)
		stock_siclkdiv = read32(HW_SICLKDIV);

	write32(HW_SICLKDIV, fxdiv ? (stock_siclkdiv * khz_for(fxdiv) + STOCK_KHZ / 2) / STOCK_KHZ :
				     stock_siclkdiv);
}

/* pause refresh to prevent massive blocks of corruption if we lose the race */
static void refresh_pause(void)
{
	write16(MEM_REFRESH, 0);
	/* let a refresh already under way finish */
	udelay(2);
}

static void refresh_unpause(void)
{
	udelay(2);
	write16(MEM_REFRESH, live_refresh ? live_refresh : stock_refresh);
}

static void set_fxdiv(u32 fxdiv)
{
	int bollywood = ((read32(HW_VERSION) >> 4) & 0xf) >= 2;

	mask32(HW_PLLSYSEXT, 0x1ff, bollywood ? fxdiv : fxdiv * 2);
}

/* MEM_REFRESH to go with a live clock, 0 = leave it at the stock one */
static u16 new_refresh(u32 fxdiv)
{
	return recovery_stock_refresh() ? 0 : refresh_for(fxdiv);
}

static void do_suspend(const struct pm_gating *g)
{
	DBG("do_suspend entry: ");
	recalc_clocks();

	/* change the divider while FX isn't the live clock */
	saved_extdiv = read32(HW_PLLSYSEXT) & 0x1ff;
	if (change_fxdiv && !clk_hop) {
		set_fxdiv(idle_fxdiv);
		udelay(20000);
	}

	/* while on a live clock, what is there is not the stock refresh */
	if (!live_fxdiv) {
		stock_refresh = read16(MEM_REFRESH);
		stock_extdiv = saved_extdiv;
	}
	refresh_pause();
	set32(HW_CLOCKS, HW_CLOCKS_FX);
	refresh_unpause();
	/* DSKPLL follows the FX clock */
	clear32(HW_RESETS, HW_RESETS_RSTB_DSKPLL);
	udelay(10);
	set32(HW_PLLDSK, 1 << 6);
	set32(HW_RESETS, HW_RESETS_RSTB_DSKPLL);
	udelay(20);
	udelay(500);

	set32(HW_BOOT0, 1 << 13);
	clear32(HW_IOPWRCTRL, g->iopwr_clr);

	if (g->ifpower)
		write32(HW_IFPOWER, g->ifpower);
}

/* live: keep the new FX divider, and stay on it through DSKPLL instead of going back to clk_0 */
static void do_resume(int live)
{
	DBG("do_resume entry: ");
	recalc_clocks();

	/* restore the divider while FX is live */
	set32(HW_CLOCKS, HW_CLOCKS_FX);
	udelay(2);
	if (change_fxdiv && !live) {
		refresh_pause();
		mask32(HW_PLLSYSEXT, 0x1ff, saved_extdiv);
		refresh_unpause();
		udelay(20000);
	}
	/* DSKPLL is still running off of the divider until now, change it while FX is live */
	if (clk_hop) {
		refresh_pause();
		set_fxdiv(idle_fxdiv);
		live_refresh = new_refresh(idle_fxdiv);
		refresh_unpause();
		recalc_clocks();
		udelay(20000);
	}
	/* DSKPLL goes back to SYSPLL while FX is still carrying the system */
	if (clk_back)
		clear32(HW_CLOCKS, HW_CLOCKS_SPEED);
	clear32(HW_RESETS, HW_RESETS_RSTB_DSKPLL);
	udelay(10);
	clear32(HW_PLLDSK, 0x40);
	set32(HW_RESETS, HW_RESETS_RSTB_DSKPLL);
	udelay(2);

	clear32(HW_BOOT0, 0x4000 | 0x2000);

	/* FIXME: udelay is wrong here, using longer delay to compensate */
	udelay(1500);
	refresh_pause();
	if (live && !clk_back)
		set32(HW_CLOCKS, HW_CLOCKS_SPEED);
	/* the refresh for the clock about to be selected */
	if (clk_back)
		live_refresh = 0;
	clear32(HW_CLOCKS, HW_CLOCKS_FX);
	refresh_unpause();
	/* FX isn't live anymore, leave its divider as it was for the next suspend */
	if (clk_back)
		mask32(HW_PLLSYSEXT, 0x1ff, stock_extdiv);

	/*
	 * The clock change leaves the MEM1 controller out of step, pulsing reset
	 * brings it back, the contents survive
	 * TODO: this is really sketchy
	 */
	refresh_pause();
	clear32(HW_RESETS, HW_RESETS_RSTB_MEMRSTB2);
	udelay(100);
	set32(HW_RESETS, HW_RESETS_RSTB_MEMRSTB2);
	udelay(10);
	refresh_unpause();

	DBG("switch_clocks exit: ");
	recalc_clocks();
}

static void power_arm(void)
{
	u32 in = read32(HW_GPIO1IN) & GP_POWER;

	clear32(HW_GPIO1OWNER, GP_POWER);
	clear32(HW_GPIO1DIR, GP_POWER);
	mask32(HW_GPIO1INTLVL, GP_POWER, ~in & GP_POWER);
	write32(HW_GPIO1INTFLAG, GP_POWER);
	set32(HW_GPIO1INTENABLE, GP_POWER);
	udelay(POWER_DEBOUNCE_US);
	DBG("suspend: power armed, in=%u lvl=%u flag=%u\n", in ? 1 : 0,
	    (read32(HW_GPIO1INTLVL) & GP_POWER) ? 1 : 0, (read32(HW_GPIO1INTFLAG) & GP_POWER) ? 1 : 0);
	write32(HW_GPIO1INTFLAG, GP_POWER);
}

/* Timeouts longer than one pass of the 32-bit timer (~37 minutes) are done in
 * pieces of up to 1000 seconds */
static int alarm_next(u32 *secs, u32 *ms)
{
	u32 ticks, chunk;

	if (*secs) {
		chunk = *secs > 1000 ? 1000 : *secs;

		*secs -= chunk;
		ticks = chunk * TIMER_HZ;
	}
	else if (*ms) {
		ticks = *ms * TIMER_TICKS_PER_MS;
		*ms = 0;
	}
	else
		return 0;

	/* move the alarm first: the flag is level, and clearing it while the old
	 * alarm still matches (like MINI's own periodic one) does nothing */
	write32(HW_ALARM, read32(HW_TIMER) + (ticks < 2 ? 2 : ticks));
	write32(HW_ARMIRQFLAG, IRQF_TIMER);
	return 1;
}

static u32 usb_resume_src(void)
{
	u32 src = 0, i, ports = 0;

	for (i = 0; i < EHCI_PORTS; i++)
		ports |= read32(EHCI_PORTSC(i));
	if (ports & EHCI_PORTSC_FPR)
		src |= SUSPEND_USB_EHCI;
	/* OHCI1 is left out: see usb_ack_resume() */
	if (read32(OHCI_INTSTATUS(HW_OHCI0_BASE)) & OHCI_INT_RD)
		src |= SUSPEND_USB_OHCI0;
	return src;
}

/* kill existing flags */
static void usb_ack_resume(void)
{
	write32(OHCI_INTSTATUS(HW_OHCI0_BASE), OHCI_INT_RD);
}

static u32 wait_for_wake(const struct suspend_params *p)
{
	u32 secs = p->timeout.seconds, ms = p->timeout.milliseconds;
	u32 blink = 0, last = read32(HW_TIMER), now;
	int ledon = !!(p->options & (SUSPEND_OPT_LED_ON | SUSPEND_OPT_LED_BLINK));

	/* kill it now to avoid stale events */
	if (p->wake_events & SUSPEND_WAKE_USB)
		usb_ack_resume();
	if (p->wake_events & SUSPEND_WAKE_POWER)
		power_arm();
	if (p->wake_events & SUSPEND_WAKE_TIMEOUT) {
		/* interrupts are off, but the flag only shows up if it's unmasked */
		set32(HW_ARMIRQMASK, IRQF_TIMER);
		if (!alarm_next(&secs, &ms))
			return SUSPEND_WOKE_TIMEOUT;
	}

	led(ledon);
	for (;;) {
		if ((p->wake_events & SUSPEND_WAKE_POWER) &&
		    (read32(HW_GPIO1INTFLAG) & GP_POWER))
			return SUSPEND_WOKE_POWER;
		if ((p->wake_events & SUSPEND_WAKE_TIMEOUT) &&
		    (read32(HW_ARMIRQFLAG) & IRQF_TIMER)) {
			write32(HW_ARMIRQFLAG, IRQF_TIMER);
			if (!alarm_next(&secs, &ms))
				return SUSPEND_WOKE_TIMEOUT;
		}
		if (p->wake_events & SUSPEND_WAKE_USB) {
			suspend_usb_src = usb_resume_src();
			if (suspend_usb_src)
				return SUSPEND_WOKE_USB;
		}
		if (p->options & SUSPEND_OPT_LED_BLINK) {
			now = read32(HW_TIMER);
			if (now - last >= BLINK_MS * TIMER_TICKS_PER_MS) {
				last = now;
				blink ^= 1;
				led(blink);
			}
		}
		udelay(500);
	}
}

/*
 * Switch the clocks with Broadway held and g gated, then either idle until a wake event
 * and come back on clk_0, or (live) come straight back on clk_1
 */
static u32 pm_switch(const struct suspend_params *p, const struct pm_gating *g, int live, int back)
{
	u32 saved_resets = read32(HW_RESETS);
	u32 saved_owner = read32(HW_GPIO1OWNER);
	u32 saved_dir = read32(HW_GPIO1DIR);
	u32 saved_out = read32(HW_GPIO1OUT);
	u32 saved_enable = read32(HW_GPIO1ENABLE);
	u32 saved_gpiolvl = read32(HW_GPIO1INTLVL);
	u32 saved_gpioen = read32(HW_GPIO1INTENABLE);
	u32 saved_ifpower = read32(HW_IFPOWER);
	u32 saved_irqmask = read32(HW_ARMIRQMASK);
	u32 saved_fiq = read32(HW_ARMFIQMASK);
	u32 saved_ipcctrl;
	u32 cookie, reason;
	u32 hash_before[5], hash_after[5];
	int downclock, verify = !(p->options & SUSPEND_OPT_NO_VERIFY);

	/*
	 * Only slow the clocks down if training has said which one is safe here, or
	 * the training itself is asking
	 */
	if (back) {
		/* do_resume() puts the divider back, and the map that is still in place is wanted */
		downclock = 0;
	}
	else if (live) {
		/* pm_clk_switch() has checked the divider and the map */
		idle_fxdiv = p->idle_fxdiv;
		downclock = 1;
	}
	else if (p->idle_fxdiv) {
		if (!recovery_fxdiv_valid(p->idle_fxdiv) || !recovery_load_once(p->recovery_map)) {
			DBG("suspend: bad idle divider or recovery map\n");
			return SUSPEND_WOKE_INVALID;
		}
		idle_fxdiv = p->idle_fxdiv;
		downclock = 1;
	}
	else if (p->options & SUSPEND_OPT_DOWNCLOCK) {
		if (!recovery_loaded(NULL, NULL, &idle_fxdiv)) {
			DBG("suspend: downclock asked for without a MEM1 map\n");
			return SUSPEND_WOKE_INVALID;
		}
		downclock = 1;
	}
	else
		downclock = 0;

	recovery_arm(live ? RECOVERY_LIVE : downclock ? RECOVERY_SUSPEND : RECOVERY_OFF);
	clk_back = back;
	clk_hop = live && !back && live_fxdiv;
	/* suspending while on a live clock comes back on it, with its refresh */
	if (!back)
		live_refresh = (live ? (u32)downclock : live_fxdiv) ?
			       new_refresh(live ? idle_fxdiv : live_fxdiv) : 0;
	/* the old clock is kept until do_resume() changes the divider */
	if (clk_hop)
		live_refresh = new_refresh(live_fxdiv);
	lost_active = live;
	lost_us = 0;
	lost_timer = read32(HW_TIMER);
	lost_clk_max = curSysClk;
	suspend_fixed = 0;
	suspend_uncorrectable = 0;
	suspend_usb_src = 0;

	cookie = irq_kill();

	/* the PPC may have only just finished talking to the USB Gecko */
	udelay(5000);
	DBG("suspend: enter %u%s (events %08x, timeout %us %ums, opts %04x)\n",
	    suspend_count + 1, live ? " (live)" : "", p->wake_events, p->timeout.seconds,
	    p->timeout.milliseconds, p->options);

	/* optionally make sure the next boot doesn't see the no-reset magic for debugging */
	if (p->options & SUSPEND_OPT_CLR_NORESET) {
		write32(0xfffff0, 0);
		dc_flushrange((void *)0xfffff0, 4);
	}

	/* take the slot LED and DC/DC regulator away from Broadway */
	clear32(HW_GPIO1OWNER, GP_SLOTLED | GP_DCDC);
	set32(HW_GPIO1DIR, GP_SLOTLED);
	set32(HW_GPIO1ENABLE, GP_SLOTLED);
	/* show the idle state already, so a solid LED doesn't blip off on the way in */
	led(!!(p->options & (SUSPEND_OPT_LED_ON | SUSPEND_OPT_LED_BLINK)));

	/* resetting Broadway raises the PI reset IRQ (??), whose handler would
	 * reset the whole system: keep it masked while Broadway is held */
	irq_disable(IRQ_PIRST);

#ifndef NDEBUG
	mem_sums(sums);
#endif

	/* Broadway must have flushed its caches before asking for this */
	powerpc_hang();
	set32(HW_AIPPROT, AIPPROT_ENAHBIOPI); /* just in case */

	/* MEM1 is final now, and still at full speed */
	recovery_save();
	if (verify)
		mem1_hash(hash_before);
	recovery_commit();

	set32(HW_BOOT0, 1 << 14);
	udelay(50);
	write32(HW_RESETS, (p->options & SUSPEND_OPT_KEEP_VI) ?
		(g->resets | (saved_resets & (HW_RESETS_RSTB_VI | HW_RESETS_RSTB_VI1))) : g->resets);
	udelay(50);
	DBG("suspend_enter pre-do_suspend: ");
	/* reset state */
	curPLLSYSEXT = read32(HW_PLLSYSEXT);
	curPLLSYS = read32(HW_PLLSYS);
	/* recalculate */
	recalc_clocks();
	/* always switch to FXCLK; only touch its divider if a MEM1 map makes that safe */
	change_fxdiv = downclock;
	do_suspend(g);
	if (!(p->options & SUSPEND_OPT_KEEP_FAN))
		clear32(HW_GPIO1OUT, GP_FAN);
	if (!live)
		clear32(HW_GPIO1OUT, GP_DCDC);
	if (!live)
		udelay(1000);
	DBG("suspend: idle\n");

	DBG("suspend_enter final idle: ");
	recalc_clocks();

	reason = live ? PM_SWITCHED : wait_for_wake(p);

	/* wake back up; a live switch never took the regulator away */
	if (!live) {
		set32(HW_GPIO1OUT, GP_DCDC);
		udelay(250000);
	}
	/* a live switch powers nothing down, so there is nothing to bring back */
	if (!live) {
		write32(HW_IFPOWER, saved_ifpower);
		udelay(2000);
		write32(HW_IOPWRCTRL, IOPWR_ALL);
		udelay(2000);
	}
	do_resume(live);
	if (live) {
		si_set_clock(back ? 0 : idle_fxdiv);
		live_fxdiv = back ? 0 : idle_fxdiv;
	}
	DBG("suspend_enter post-do_resume: ");
	recalc_clocks();
	udelay(2000);
	/* STM_Wakeup finishes with a hot reset; we release the blocks from
	 * reset ourselves, but keep Broadway held */
	write32(HW_RESETS, (saved_resets & ~(HW_RESETS_RSTB_CPU | HW_RESETS_SRSTB_CPU)) | (read32(HW_RESETS) & (HW_RESETS_RSTB_CPU | HW_RESETS_SRSTB_CPU)));
	udelay(2000);
	set32(HW_GPIO1OUT, GP_FAN);

	/* repair MEM1 before anything else gets to see it */
	recovery_restore(&suspend_fixed, &suspend_uncorrectable);

	/* never let Broadway run on a MEM1 that changed */
	if (verify) {
		mem1_hash(hash_after);
		if (memcmp(hash_before, hash_after, sizeof(hash_before))) {
			gecko_printf("suspend: MEM1 CHANGED: hash %08x... -> %08x..., fixed %u, uncorrectable %u\n",
				     hash_before[0], hash_after[0], suspend_fixed, suspend_uncorrectable);
			panic2(0, PANIC_MEM1VERIFY);
		}
	}
	/* the interrupt controller may have lost its state while powered down */
	write32(HW_ARMIRQMASK, saved_irqmask & ~IRQF_PIRST);
	write32(HW_ARMFIQMASK, saved_fiq);
	irq_set_alarm(20, 1);
	write32(HW_GPIO1INTENABLE, saved_gpioen);
	write32(HW_GPIO1INTLVL, saved_gpiolvl);
	write32(HW_GPIO1INTFLAG, GP_POWER);
	/* IPC interrupt on X1, lost along with the rest */
	saved_ipcctrl = read32(HW_IPC_ARMCTRL);
	write32(HW_IPC_ARMCTRL, 0x10);
	suspend_count++;

	(void)saved_ipcctrl;
	DBG("suspend: woke (%s), ipc ctrl was %08x\n",
	    live ? "live" : reason == SUSPEND_WOKE_POWER ? "power button" : "timeout", saved_ipcctrl);
#ifndef NDEBUG
	mem_report();
#endif

	/*
	 * What Broadway can't have seen, less a margin: the kernel can make up for too little
	 * of it, but not for too much.  It also misses what is left until it runs again.
	 */
	lost_account();
	lost_active = 0;
	suspend_lost_us = lost_us - (lost_us / 16 + 1000);
	if (lost_us < lost_us / 16 + 1000)
		suspend_lost_us = 0;
	/* a live switch also costs Broadway a cache flush and restart, which the RTC puts at over 14ms */
	if (live)
		suspend_lost_us += 12000;
	suspend_sysclk = curSysClk;

	if (p->resume_entry)
		powerpc_upload_stub(p->resume_entry);

	write32(HW_GPIO1OUT, saved_out);
	write32(HW_GPIO1DIR, saved_dir);
	write32(HW_GPIO1ENABLE, saved_enable);
	write32(HW_GPIO1OWNER, saved_owner);

	if (p->resume_entry) {
		powerpc_reset_nodelay();
		/* FIXME */
		write32(HW_ARMIRQFLAG, IRQF_PIRST);
		irq_enable(IRQ_PIRST);
	}
	irq_restore(cookie);
	return reason;
}

u32 suspend_enter(const struct suspend_params *p)
{
	if (!p->wake_events || (p->wake_events & ~SUSPEND_WAKE_KNOWN)) {
		DBG("suspend: bad wake events %08x\n", p->wake_events);
		return SUSPEND_WOKE_INVALID;
	}

	return pm_switch(p, &idle_gating, 0, 0);
}

/*
 * Nothing but Broadway is held in reset or gated, so that every device carries on at the new
 * clock: the video keeps scanning out, and the rest comes back without being re-initialized.
 * p->idle_fxdiv is the clock to go to, 194MHz, 162MHz or 138MHz, or 0 to go back to the stock
 * one.  Only the clocks which the loaded live map covers can be gone to, and MEM1 is repaired
 * as it says.  Training passes its own map in p->recovery_map, which lifts that restriction.
 * Returns PM_SWITCHED if it went through, or a PM_CLK_E_* without having done anything.
 */
u32 pm_clk_switch(const struct suspend_params *p)
{
	struct pm_gating live_gating = {
		.resets = read32(HW_RESETS) & ~(HW_RESETS_RSTB_CPU | HW_RESETS_SRSTB_CPU),
	};
	int back = !p->idle_fxdiv;

	if (p->wake_events || !p->resume_entry) {
		DBG("pm: live switch needs no wake events and a resume entry\n");
		return PM_CLK_E_ARGS;
	}

	if (back) {
		if (!live_fxdiv)
			return PM_CLK_E_SAME;
	}
	else {
		if (p->idle_fxdiv != PM_IDLE_DIV_194MHZ && p->idle_fxdiv != PM_IDLE_DIV_162MHZ &&
		    p->idle_fxdiv != PM_IDLE_DIV_138MHZ)
			return PM_CLK_E_ARGS;
		if (p->idle_fxdiv == live_fxdiv)
			return PM_CLK_E_SAME;
	}

	if (p->recovery_map) {
		if (!recovery_load_live(p->recovery_map))
			return PM_CLK_E_ARGS;
	}
	/* going back is always possible */
	else if (!back && !(recovery_live_clocks() & PM_LIVE_CLOCK_BIT(p->idle_fxdiv)))
		return PM_CLK_E_UNTRAINED;

	return pm_switch(p, &live_gating, 1, back);
}
