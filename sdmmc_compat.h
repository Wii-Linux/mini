/*
 * MINI - SD/MMC - Compatibility with the NPLL SD/MMC stack
 *
 * The SDHC/MMC drivers are derived from NPLL's, which in turn are derived
 * from seL4 projects_libs libsdhcdrivers:
 * Copyright 2017, Data61, CSIRO (ABN 41 687 119 230)
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _INTERNAL_SDMMC_COMPAT_H
#define _INTERNAL_SDMMC_COMPAT_H

#include <stdbool.h>
#include "types.h"
#include "utils.h"
#include "gecko.h"
#include "hollywood.h"
#include "irq.h"
#include "memory.h"
#include "string.h"

typedef unsigned int uint;
typedef u32 uintptr_t;

#define BIT(n) (1u << (n))
#define UNUSED __attribute__((unused))
#define ALIGN(x) ALIGNED(x)
#define assert(x) ((void)0)

/* the strings cost SRAM, so the driver's own logging is only built in when debugging it */
#ifdef SDMMC_DEBUG
#define ZF_LOGE(fmt, ...) gecko_printf("sd: " fmt "\n", ##__VA_ARGS__)
#else
#define ZF_LOGE(...) (void)0
#endif
#define ZF_LOGD(...) (void)0

#define mdelay(ms) udelay((u32)(ms) * 1000u)
#define msleep(ms) mdelay(ms)

/*
 * The SDHC registers only take 32-bit accesses, so the smaller ones are
 * done as a read-modify-write of the word they live in.
 */
static inline void _revLEwritel(volatile void *a, u32 v) {
	write32((u32)a, v);
}

static inline void _revLEwritew(volatile void *a, u16 v) {
	u32 addr = (u32)a, shift = (addr & 0x2u) * 8u;

	write32(addr & ~0x3u, (read32(addr & ~0x3u) & ~(0xffffu << shift)) | ((u32)v << shift));
}

static inline void _revLEwriteb(volatile void *a, u8 v) {
	u32 addr = (u32)a, shift = (addr & 0x3u) * 8u;

	write32(addr & ~0x3u, (read32(addr & ~0x3u) & ~(0xffu << shift)) | ((u32)v << shift));
}

static inline u32 _revLEreadl(volatile void *a) {
	return read32((u32)a);
}

static inline u16 _revLEreadw(volatile void *a) {
	u32 addr = (u32)a;

	return (u16)(read32(addr & ~0x3u) >> ((addr & 0x2u) * 8u));
}

static inline u8 _revLEreadb(volatile void *a) {
	u32 addr = (u32)a;

	return (u8)(read32(addr & ~0x3u) >> ((addr & 0x3u) * 8u));
}

#define revLEwritel(a, v) _revLEwritel((volatile void *)(a), v)
#define revLEwritew(a, v) _revLEwritew((volatile void *)(a), v)
#define revLEwriteb(a, v) _revLEwriteb((volatile void *)(a), v)
#define revLEreadl(a) _revLEreadl((volatile void *)(a))
#define revLEreadw(a) _revLEreadw((volatile void *)(a))
#define revLEreadb(a) _revLEreadb((volatile void *)(a))

/*
 * Timing, on top of the 32-bit Starlet timer.  It wraps after ~37 minutes,
 * which is fine for the sub-second spans these are used for.
 */
static inline u32 mftb(void) {
	return read32(HW_TIMER);
}

static inline bool T_HasElapsed(u32 startTB, u32 usecSince) {
	/* split so that multi-second timeouts can't overflow 32 bits */
	u32 ticks = (usecSince / 1000) * TIMER_TICKS_PER_MS + (usecSince % 1000) * TIMER_TICKS_PER_MS / 1000;

	return (read32(HW_TIMER) - startTB) >= ticks;
}

#define IRQ_DisableSave() irq_kill()
#define IRQ_Restore(cookie) irq_restore(cookie)

#define dcache_invalidate(ptr, len) dc_invalidaterange((ptr), (len))

/* no heap, the stack only ever needs a handful of small objects */
void *sdmmc_malloc(size_t size);
void sdmmc_free(void *ptr);
#define malloc sdmmc_malloc
#define free sdmmc_free

/* card insertion/removal detected by the SDHC IRQ handler */
void sdmmc_card_event(void);

#endif /* _INTERNAL_SDMMC_COMPAT_H */
