/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	SD/MMC interface

Copyright (C) 2008, 2009	Sven Peter <svenpeter@gmail.com>

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#ifndef __SDMMC_H__
#define __SDMMC_H__

#include "types.h"
#ifdef CAN_HAZ_IPC
#include "ipc.h"
#endif

#define SDMMC_DEFAULT_BLOCKLEN		512

#define SDMMC_NO_CARD			1
#define SDMMC_NEW_CARD			2
#define SDMMC_INSERTED			3

/* bring up the host controller and look for a card */
void sdmmc_init(void);
void sdmmc_exit(void);
void sdmmc_irq(void);

void sdmmc_needs_discover(void);
int sdmmc_check_card(void);
int sdmmc_ack_card(void);
int sdmmc_read(u32 blk_start, u32 blk_count, void *data);
int sdmmc_write(u32 blk_start, u32 blk_count, void *data);
int sdmmc_get_sectors(void);

#ifdef CAN_HAZ_IPC
void sdhc_ipc(volatile ipc_request *req);
void sdmmc_ipc(volatile ipc_request *req);
#endif

#endif
