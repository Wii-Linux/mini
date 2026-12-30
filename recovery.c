/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	save and repair known-bad parts of MEM1 around suspend

Copyright (C) 2026 		Techflash

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include "types.h"
#include "utils.h"
#include "memory.h"
#include "recovery.h"

#define SRAMWORK __attribute__((section(".bss.sramwork")))

#define REGION_WORDS	(PM_REGION_BYTES / 4)
#define LINE_WORDS	(PM_LINE_BYTES / 4)

/*
 * Everything needed during the suspend is held in SRAM: the addresses of the loaded maps,
 * and what recovery_save() read from them.  Which of the two is big depends on the method,
 * so they share one buffer: the data at the start, and the addresses after it.
 *   WORDS, ECC: one word per entry for each, at most PM_MAX_WORDS (== PM_MAX_LINES)
 *   FULL:       REGION_WORDS words per region of data fill all of it, so the few
 *               addresses are kept on their own
 */
#define SMALL_WORDS	PM_MAX_WORDS
#define FULL_WORDS	(PM_MAX_REGIONS * REGION_WORDS)
#if PM_MAX_WORDS != PM_MAX_LINES || FULL_WORDS != 2 * SMALL_WORDS
#error "recovery buffer layout assumes PM_MAX_WORDS == PM_MAX_LINES == half of the FULL data"
#endif
static u32 buf[FULL_WORDS] SRAMWORK;
static u32 region_addrs[PM_MAX_REGIONS];
/* the live map is small, and has to stay loaded next to the other one */
static u32 live_addrs[PM_LIVE_MAX_WORDS] SRAM_BSS;
static u32 *const data = buf;

struct map {
	u32 method;		/* including the flags */
	u32 count;
	u32 fxdiv;
	u32 *addrs;
	int loaded;
};
static struct map susp_map, live_map = { .addrs = live_addrs };
/* the map for the current suspend or switch, NULL for none */
static struct map *armed;

/* one line as seen in memory right now */
static void read_line(u32 addr, u32 *w)
{
	u32 i;

	dc_invalidaterange((void *)addr, PM_LINE_BYTES);
	for (i = 0; i < LINE_WORDS; i++)
		w[i] = read32(addr + i * 4);
}

/*
 * Single error correcting, double error detecting code over a 256-bit line:
 * XOR of the 1-based positions of all set bits (9 bits), plus overall parity
 */
static u32 line_code(const u32 *w)
{
	u32 i, v, pos, syndrome = 0, parity = 0;

	for (i = 0; i < LINE_WORDS; i++) {
		for (v = w[i]; v; v &= v - 1) {
			pos = __builtin_ctz(v);
			syndrome ^= i * 32 + pos + 1;
			parity ^= 1;
		}
	}
	return syndrome | (parity << 16);
}

int recovery_fxdiv_valid(u32 div)
{
	return div == PM_IDLE_DIV_162MHZ || div == PM_IDLE_DIV_121MHZ || div == PM_IDLE_DIV_97MHZ ||
	       div == PM_IDLE_DIV_81MHZ || div == PM_IDLE_DIV_54MHZ;
}

/* in MEM1 or MEM2 */
static int map_addr_ok(u32 a)
{
	return a && !(a & 31) && (a < PM_MEM1_BYTES || (a >= 0x10000000 && a < 0x14000000));
}

/* copy a map into SRAM; leaves nothing behind if it's bad */
static int read_map(u32 map_phys, struct map *m)
{
	const struct pm_recovery_map *map = (const struct pm_recovery_map *)map_phys;
	int live = m == &live_map;
	u32 i, max, align, n, method;

	m->loaded = 0;
	m->method = PM_RECOVERY_NONE;
	m->count = 0;
	m->fxdiv = 0;

	if (!map_addr_ok(map_phys))
		return 0;

	dc_invalidaterange((void *)map, 32);
	if (map->magic != (live ? PM_LIVE_MAGIC : PM_RECOVERY_MAGIC))
		return 0;
	method = map->method & PM_RECOVERY_METHOD_MASK;
	n = map->count;

	switch (method) {
	case PM_RECOVERY_NONE:
		max = 0;
		align = 4;
		break;
	case PM_RECOVERY_WORDS:
		max = live ? PM_LIVE_MAX_WORDS : PM_MAX_WORDS;
		align = 4;
		break;
	case PM_RECOVERY_FULL:
		max = live ? PM_LIVE_MAX_REGIONS : PM_MAX_REGIONS;
		align = PM_REGION_BYTES;
		break;
	case PM_RECOVERY_ECC:
		max = live ? PM_LIVE_MAX_LINES : PM_MAX_LINES;
		align = PM_LINE_BYTES;
		break;
	default:
		return 0;
	}
	if (n > max)
		return 0;

	if (!live)
		m->addrs = method == PM_RECOVERY_FULL ? region_addrs : buf + SMALL_WORDS;

	/* a zero-length invalidate would loop forever */
	if (n)
		dc_invalidaterange((void *)map->addr, ALIGN_FORWARD(n * 4, 32));

	for (i = 0; i < n; i++) {
		u32 a = map->addr[i];

		if (a & (align - 1) || a >= PM_MEM1_BYTES)
			return 0;
		m->addrs[i] = a;
	}

	m->method = map->method;
	m->count = n;
	m->fxdiv = map->fxdiv;
	return 1;
}

int recovery_load(u32 map_phys)
{
	if (map_addr_ok(map_phys)) {
		dc_invalidaterange((void *)map_phys, 32);
		if (read32(map_phys) == PM_LIVE_MAGIC)
			return recovery_load_live(map_phys);
	}

	susp_map.loaded = 0;
	if (!map_phys)
		return 1;

	if (!read_map(map_phys, &susp_map) || !recovery_fxdiv_valid(susp_map.fxdiv))
		return 0;

	susp_map.loaded = 1;
	return 1;
}

int recovery_loaded(u32 *m, u32 *n, u32 *div)
{
	if (m)
		*m = susp_map.loaded ? susp_map.method & PM_RECOVERY_METHOD_MASK : 0;
	if (n)
		*n = susp_map.loaded ? susp_map.count : 0;
	if (div)
		*div = susp_map.loaded ? susp_map.fxdiv : 0;

	return susp_map.loaded;
}

int recovery_load_once(u32 map_phys)
{
	susp_map.loaded = 0;
	if (!map_phys) {
		susp_map.method = PM_RECOVERY_NONE;
		susp_map.count = 0;
		return 1;
	}

	return read_map(map_phys, &susp_map);
}

int recovery_load_live(u32 map_phys)
{
	live_map.loaded = read_map(map_phys, &live_map);
	return live_map.loaded;
}

u32 recovery_live_clocks(void)
{
	return live_map.loaded ? live_map.fxdiv : 0;
}

void recovery_arm(int which)
{
	armed = which == RECOVERY_SUSPEND ? &susp_map : which == RECOVERY_LIVE ? &live_map : NULL;
}

int recovery_stock_refresh(void)
{
	return armed && (armed->method & PM_RECOVERY_STOCK_REFRESH);
}

/*
 * The newest writes to MEM1 can read back fine and still not survive a suspend, seen on
 * a Wii mini.  Rewriting the end of every MiB pushes older writes out to where they're
 * kept, and these tails, which may be lost in the process, are put back afterwards
 */
#define TAIL_STRIDE		0x00100000
#define TAIL_BYTES		256
#define TAILS			(PM_MEM1_BYTES / TAIL_STRIDE)
static u32 tails[TAILS][TAIL_BYTES / 4] SRAM_BSS;
static int committed;

static u32 tail_addr(u32 t)
{
	return (t + 1) * TAIL_STRIDE - TAIL_BYTES;
}

static void tail_write(u32 t, u32 inv)
{
	u32 a = tail_addr(t), i;

	for (i = 0; i < TAIL_BYTES / 4; i++)
		write32(a + i * 4, tails[t][i] ^ inv);
	dc_flushrange((void *)a, TAIL_BYTES);
}

static void tail_read(u32 t, u32 *out)
{
	u32 a = tail_addr(t), i, v;

	dc_invalidaterange((void *)a, TAIL_BYTES);
	for (i = 0; i < TAIL_BYTES / 4; i++) {
		v = read32(a + i * 4);
		if (out)
			out[i] = v;
	}
}

void recovery_commit(void)
{
	u32 t;

	/* only skipped where training has found that it isn't needed */
	committed = !armed || !(armed->method & PM_RECOVERY_NO_COMMIT);

	for (t = 0; committed && t < TAILS; t++) {
		tail_read(t, tails[t]);
		tail_write(t, ~0u);
		tail_read(t, NULL);
		tail_write(t, 0);
		tail_read(t, NULL);
	}
}

/* Broadway must be halted with its caches flushed, and MEM1 must be reliable */
void recovery_save(void)
{
	u32 w[LINE_WORDS];
	u32 i, j, *addrs;

	for (i = 0; armed && i < armed->count; i++) {
		addrs = armed->addrs;
		switch (armed->method & PM_RECOVERY_METHOD_MASK) {
		case PM_RECOVERY_WORDS:
			dc_invalidaterange((void *)(addrs[i] & ~31), 32);
			data[i] = read32(addrs[i]);
			break;
		case PM_RECOVERY_FULL:
			dc_invalidaterange((void *)addrs[i], PM_REGION_BYTES);
			for (j = 0; j < REGION_WORDS; j++)
				data[i * REGION_WORDS + j] = read32(addrs[i] + j * 4);
			break;
		case PM_RECOVERY_ECC:
			read_line(addrs[i], w);
			data[i] = line_code(w);
			break;
		}
	}
}

/*
 * MEM1 must be reliable again.  Fixed counts the words (ECC: bits) that
 * had changed, uncorrectable the ECC lines with more damage than the code can fix.
 */
void recovery_restore(u32 *fixed, u32 *uncorrectable)
{
	u32 w[LINE_WORDS];
	u32 i, j, a, code, syndrome, parity;

	*fixed = 0;
	*uncorrectable = 0;

	/* before the repairs, which may be to words in the tails */
	for (i = 0; committed && i < TAILS; i++)
		tail_write(i, 0);
	committed = 0;

	for (i = 0; armed && i < armed->count; i++) {
		a = armed->addrs[i];
		switch (armed->method & PM_RECOVERY_METHOD_MASK) {
		case PM_RECOVERY_WORDS:
			/* never write back a line cached from before the suspend */
			dc_invalidaterange((void *)(a & ~31), 32);
			if (read32(a) != data[i]) {
				(*fixed)++;
				write32(a, data[i]);
				dc_flushrange((void *)(a & ~31), 32);
			}
			break;
		case PM_RECOVERY_FULL:
			dc_invalidaterange((void *)a, PM_REGION_BYTES);
			for (j = 0; j < REGION_WORDS; j++) {
				if (read32(a + j * 4) != data[i * REGION_WORDS + j]) {
					(*fixed)++;
					write32(a + j * 4, data[i * REGION_WORDS + j]);
				}
			}
			dc_flushrange((void *)a, PM_REGION_BYTES);
			break;
		case PM_RECOVERY_ECC:
			read_line(a, w);
			code = line_code(w);
			syndrome = (code ^ data[i]) & 0xffff;
			parity = (code ^ data[i]) >> 16;
			if (!syndrome && !parity)
				break;
			if (!parity || !syndrome || syndrome > PM_LINE_BYTES * 8) {
				(*uncorrectable)++;
				break;
			}
			j = (syndrome - 1) / 32;
			write32(a + j * 4, w[j] ^ (1u << ((syndrome - 1) % 32)));
			dc_flushrange((void *)a, PM_LINE_BYTES);
			(*fixed)++;
			break;
		}
	}
}
