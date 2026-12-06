/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	glue layer for FatFs

Copyright (C) 2008, 2009	Sven Peter <svenpeter@gmail.com>
Copyright (C) 2008, 2009	Haxx Enterprises <bushing@gmail.com>

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include "ff.h"
#include "diskio.h"
#include <string.h>
#include <stdbool.h>
#include "sdmmc.h"

#ifndef MEM2_BSS
#define MEM2_BSS
#endif

static u8 buffer[512] MEM2_BSS ALIGNED(32);

/* the SDHC's DMA only reaches MEM1 and MEM2, not our SRAM */
static bool dma_reachable(const void *ptr, u32 len)
{
	u32 start = (u32)ptr;
	u32 end = start + len;

	if (start & 31)
		return false;

	return end <= 0x01800000 || (start >= 0x10000000 && end <= 0x14000000);
}

// Initialize a Drive
DSTATUS disk_initialize (BYTE drv) {
	if (sdmmc_check_card() == SDMMC_NO_CARD)
		return STA_NOINIT;

	sdmmc_ack_card();
	return disk_status(drv);
}

// Return Disk Status
DSTATUS disk_status (BYTE drv) {
	(void)drv;
	if (sdmmc_check_card() == SDMMC_INSERTED)
		return 0;
	else
		return STA_NODISK;
}

// Read Sector(s)
DRESULT disk_read (BYTE drv, BYTE *buff, LBA_t sector, UINT count) {
	UINT i;
	(void)drv;

	/* straight into the caller's buffer when the DMA can do so */
	if (dma_reachable(buff, count * 512))
		return sdmmc_read(sector, count, buff) ? RES_ERROR : RES_OK;

	for (i = 0; i < count; i++) {
		if (sdmmc_read(sector+i, 1, buffer) != 0)
			return RES_ERROR;
		memcpy(buff + i * 512, buffer, 512);
	}

	return RES_OK;
}

// Write Sector(s)
#if FF_FS_READONLY == 0
DRESULT disk_write (BYTE drv, const BYTE *buff, LBA_t sector, UINT count) {
	UINT i;
	(void)drv;

	if (dma_reachable(buff, count * 512))
		return sdmmc_write(sector, count, (void *)buff) ? RES_ERROR : RES_OK;

	for (i = 0; i < count; i++) {
		memcpy(buffer, buff + i * 512, 512);

		if(sdmmc_write(sector + i, 1, buffer) != 0)
			return RES_ERROR;
	}

	return RES_OK;
}
#endif /* _READONLY */

#if _USE_IOCTL == 1
DRESULT disk_ioctl (BYTE drv, BYTE ctrl, void *buff) {
	if (ctrl == CTRL_SYNC)
		return RES_OK;

	return RES_PARERR;
}
#endif /* _USE_IOCTL */
