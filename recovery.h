/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	MEM1 map: which idle clock a console can use, and what to repair after suspend

Copyright (C) 2026 		Techflash

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#ifndef __RECOVERY_H__
#define __RECOVERY_H__

/* this header is also built into the PowerPC side, so it uses no other headers */

#define PM_RECOVERY_MAGIC	0x524d4150	/* 'RMAP': for suspend */
#define PM_LIVE_MAGIC		0x4c4d4150	/* 'LMAP': for live clock switching */

#define PM_RECOVERY_NONE	0	/* healthy, nothing to repair */
#define PM_RECOVERY_WORDS	1	/* addr[] are words, saved and restored */
#define PM_RECOVERY_FULL	2	/* addr[] are PM_REGION_BYTES regions, saved and restored */
#define PM_RECOVERY_ECC		3	/* addr[] are 32-byte lines, one bit per line is correctable */

/*
 * The above is the low byte of the method, these are what else training found.  Without
 * PM_RECOVERY_NO_COMMIT, the newest writes are pushed out of MEM1's internal cache first
 */
#define PM_RECOVERY_METHOD_MASK	0xff
#define PM_RECOVERY_NO_COMMIT	0x100
#define PM_RECOVERY_STOCK_REFRESH 0x200	/* live only: don't change MEM_REFRESH */

#define PM_REGION_BYTES		1024
#define PM_LINE_BYTES		32

/* limits of MINI's SRAM work buffer */
#define PM_MAX_WORDS		2048
#define PM_MAX_REGIONS		16
#define PM_MAX_LINES		2048

/* a live map is held on top of the suspend one, so it has less room */
#define PM_LIVE_MAX_WORDS	512
#define PM_LIVE_MAX_REGIONS	5
#define PM_LIVE_MAX_LINES	512

/* in a live map's fxdiv field: the clocks that it covers */
#define PM_LIVE_CLOCK_BIT(fxdiv) (1u << ((fxdiv) / 2))

#define PM_MEM1_BYTES		0x01800000

/* idle clock: FX divider in Bollywood units (MINI doubles it for Hollywood) */
#define PM_IDLE_DIV_194MHZ	0x0a	/* live switching only */
#define PM_IDLE_DIV_162MHZ	0x0c
#define PM_IDLE_DIV_138MHZ	0x0e	/* live switching only */
#define PM_IDLE_DIV_121MHZ	0x10
#define PM_IDLE_DIV_97MHZ	0x14
#define PM_IDLE_DIV_81MHZ	0x18
#define PM_IDLE_DIV_54MHZ	0x24

/*
 * 32-byte aligned, in MEM1 or MEM2.  The same layout is what is stored in
 * /npll/mem1crpt.inf (and mem1live.inf), big endian, 16 + 4 * count bytes.
 */
struct pm_recovery_map {
	unsigned int magic;
	unsigned int method;
	unsigned int count;
	unsigned int fxdiv;		/* PM_IDLE_DIV_* to downclock to, or PM_LIVE_CLOCK_BIT()s */
	unsigned int addr[];		/* physical MEM1 addresses */
};

#ifdef __arm__
/*
 * Either kind of map, told apart by its magic.  The suspend one is kept for
 * SUSPEND_OPT_DOWNCLOCK, 0 unloads it.  Returns 0 if it was bad
 */
int recovery_load(unsigned int map_phys);
/* returns non-zero if one is loaded */
int recovery_loaded(unsigned int *method, unsigned int *count, unsigned int *fxdiv);
/* for a single suspend at an explicit clock (training): replaces any loaded map */
int recovery_load_once(unsigned int map_phys);

/* the clocks that the live map covers, 0 without one */
unsigned int recovery_live_clocks(void);
/* training: a live map for this and the following switches, which replaces the loaded one */
int recovery_load_live(unsigned int map_phys);

/* which map the next save/commit/restore goes by */
#define RECOVERY_OFF		0	/* no repair, but still commit */
#define RECOVERY_SUSPEND	1
#define RECOVERY_LIVE		2
void recovery_arm(int which);
int recovery_stock_refresh(void);
void recovery_save(void);
/* Broadway must be halted, and nothing may write MEM1 after this until the resume */
void recovery_commit(void);
void recovery_restore(unsigned int *fixed, unsigned int *uncorrectable);
int recovery_fxdiv_valid(unsigned int div);
#endif

#endif
