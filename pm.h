/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	power management - suspend (yellow LED / idle) and clock management support

Copyright (C) 2026 		Techflash

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#ifndef __SUSPEND_H__
#define __SUSPEND_H__

#include "types.h"

#define SUSPEND_WAKE_POWER	(1u << 0)	/* power button */
#define SUSPEND_WAKE_TIMEOUT	(1u << 1)	/* timeout elapsed (Hollywood alarm) */
#define SUSPEND_WAKE_USB	(1u << 2)	/* USB remote wakeup (EHCI/OHCI resume detect) */
#define SUSPEND_WAKE_KNOWN	(SUSPEND_WAKE_POWER | SUSPEND_WAKE_TIMEOUT | SUSPEND_WAKE_USB)

#define SUSPEND_OPT_LED_ON	(1u << 0)	/* slot LED solid on while suspended */
#define SUSPEND_OPT_LED_BLINK	(1u << 1)	/* slot LED heartbeat while suspended (wins over LED_ON) */
#define SUSPEND_OPT_KEEP_FAN	(1u << 2)	/* leave the fan alone (default: off while suspended) */
#define SUSPEND_OPT_CLR_NORESET	(1u << 3)	/* clear the PPC no-reset magic in MEM1 first */
#define SUSPEND_OPT_DOWNCLOCK	(1u << 4)	/* idle at the loaded MEM1 map's clock and
						   repair what it lists; fails without one */
#define SUSPEND_OPT_KEEP_VI	(1u << 5)	/* don't reset VI while idle (its core clock is gated
						   either way): a VI held in reset makes the AVE drive
						   a signal, so repeated suspends flash the display */
#define SUSPEND_OPT_NO_VERIFY	(1u << 6)	/* don't hash MEM1 before and after (default: hash it,
						   and panic with Broadway held if it changed) */

struct suspend_params {
	u32 wake_events;		/* SUSPEND_WAKE_* */
	struct {
		u32 seconds;
		u16 milliseconds;
	} timeout;
	u16 options;			/* SUSPEND_OPT_* */
	u32 resume_entry;		/* physical address Broadway restarts at,
					   0 = leave Broadway held in reset */
	u32 idle_fxdiv;			/* training only: downclock to this PM_IDLE_DIV_*
					   whatever the options say, 0 = no override */
	u32 recovery_map;		/* training only: one-shot map to go with
					   idle_fxdiv, 0 = no recovery */
};

/* Reasons returned by suspend_enter() (and in the IPC reply) */
#define SUSPEND_WOKE_INVALID	0		/* nothing was done: bad parameters */
#define SUSPEND_WOKE_POWER	SUSPEND_WAKE_POWER
#define SUSPEND_WOKE_TIMEOUT	SUSPEND_WAKE_TIMEOUT
#define SUSPEND_WOKE_USB	SUSPEND_WAKE_USB

/* which controllers saw the resume in the last suspend_enter() */
#define SUSPEND_USB_EHCI	(1u << 0)
#define SUSPEND_USB_OHCI0	(1u << 1)

u32 suspend_enter(const struct suspend_params *p);

/* what the recovery map repaired in the last suspend_enter() */
extern u32 suspend_fixed, suspend_uncorrectable;
extern u32 suspend_usb_src;

#endif
