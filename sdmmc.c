/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	SD/MMC interface, on top of the SDHC and MMC drivers ported from NPLL

Copyright (C) 2008, 2009	Sven Peter <svenpeter@gmail.com>
Copyright (C) 2025-2026		Techflash

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

#include "sdmmc_compat.h"
#include "sdmmc.h"
#include "mmc.h"
#include "sdhc.h"
#include "ipc.h"

/* most blocks a single data command is given, to stay under the SDHC block counter and SDMA boundary */
#define MAX_BLOCKS_PER_CMD 512

/* the card detect line is bouncy while inserting, only init once it settles */
#define DEBOUNCE_US (250 * 1000)

/*
 * Objects live at once: the SDHC state, the card, and the command and its data
 * for a blocking transfer.  Kept tight, MEM2_BSS has to fit in the page below the IPC pointer.
 */
#define POOL_SLOTS 6
#define POOL_SLOT_SIZE 80

_Static_assert(sizeof(struct sdhc) <= POOL_SLOT_SIZE, "SDHC state doesn't fit in a pool slot");
_Static_assert(sizeof(struct mmc_card) <= POOL_SLOT_SIZE, "card doesn't fit in a pool slot");
_Static_assert(sizeof(struct mmc_cmd) <= POOL_SLOT_SIZE, "command doesn't fit in a pool slot");
_Static_assert(sizeof(struct mmc_data) <= POOL_SLOT_SIZE, "data doesn't fit in a pool slot");

static u8 pool[POOL_SLOTS][POOL_SLOT_SIZE] MEM2_BSS ALIGNED(16);
static bool poolUsed[POOL_SLOTS];

static sdio_host_dev_t sdio MEM2_BSS;
static mmc_card_t mmc;
static bool sdhcReady;
static bool newCard;
static u32 numSectors;
static volatile bool discoverPending;
static bool lastPresent;

void *sdmmc_malloc(size_t size)
{
	u32 i, cookie;

	if (size > POOL_SLOT_SIZE)
		return NULL;

	cookie = irq_kill();
	for (i = 0; i < POOL_SLOTS; i++) {
		if (!poolUsed[i]) {
			poolUsed[i] = true;
			irq_restore(cookie);
			return pool[i];
		}
	}
	irq_restore(cookie);

	return NULL;
}

void sdmmc_free(void *ptr)
{
	u32 i, cookie;

	if (!ptr)
		return;

	cookie = irq_kill();
	for (i = 0; i < POOL_SLOTS; i++) {
		if (ptr == pool[i])
			poolUsed[i] = false;
	}
	irq_restore(cookie);
}

static void sdmmc_drop_card(void)
{
	free(mmc);
	mmc = NULL;
	numSectors = 0;
}

void sdmmc_card_event(void)
{
	bool present = !!(sdio_get_present_state(&sdio) & SDHC_PRES_STATE_CINST);

	/* called from the IRQ handler: let the slow queue do the actual work, once per edge */
	if (present == lastPresent)
		return;

	lastPresent = present;
	if (discoverPending)
		return;

	discoverPending = true;
	ipc_enqueue_slow(IPC_DEV_SDHC, IPC_SDHC_DISCOVER, 0);
}

void sdmmc_needs_discover(void)
{
	long long capacity;
	int ret;

	discoverPending = false;
	lastPresent = !!(sdio_get_present_state(&sdio) & SDHC_PRES_STATE_CINST);
	sdmmc_drop_card();
	newCard = true;

	if (sdio_reset(&sdio)) {
		gecko_printf("sdmmc: host reset failed\n");
		return;
	}

	if (!(sdio_get_present_state(&sdio) & SDHC_PRES_STATE_CINST))
		return;

	udelay(DEBOUNCE_US);
	if (!(sdio_get_present_state(&sdio) & SDHC_PRES_STATE_CINST))
		return;

	ret = mmc_init(&sdio, &mmc);
	if (ret) {
		gecko_printf("sdmmc: mmc_init failed with %d\n", ret);
		mmc = NULL;
		return;
	}

	capacity = mmc_card_capacity(mmc);
	if (capacity <= 0) {
		gecko_printf("sdmmc: failed to get card capacity\n");
		sdmmc_drop_card();
		return;
	}
	numSectors = (u32)(capacity >> 9);
}

int sdmmc_check_card(void)
{
	if (!mmc)
		return SDMMC_NO_CARD;

	if (newCard)
		return SDMMC_NEW_CARD;

	return SDMMC_INSERTED;
}

int sdmmc_ack_card(void)
{
	if (newCard) {
		newCard = false;
		return 0;
	}

	return -1;
}

int sdmmc_read(u32 blk_start, u32 blk_count, void *data)
{
	u8 *dest = data;
	u32 n;
	long ret;

	if (!mmc) {
		gecko_printf("sdmmc: READ: no card inserted.\n");
		return -1;
	}

	if (newCard) {
		gecko_printf("sdmmc: new card inserted but not acknowledged yet.\n");
		return -1;
	}

	while (blk_count) {
		n = blk_count < MAX_BLOCKS_PER_CMD ? blk_count : MAX_BLOCKS_PER_CMD;

		dc_invalidaterange(dest, n * SDMMC_DEFAULT_BLOCKLEN);
		ret = mmc_block_read(mmc, blk_start, n, dest, (uintptr_t)dest, NULL, NULL);
		ahb_flush_from(AHB_SDHC);
		if (ret != (long)(n * SDMMC_DEFAULT_BLOCKLEN)) {
			gecko_printf("sdmmc: read of %u blocks at %u failed with %d\n", n, blk_start, (int)ret);
			return -1;
		}

		blk_start += n;
		blk_count -= n;
		dest += n * SDMMC_DEFAULT_BLOCKLEN;
	}

	return 0;
}

int sdmmc_write(u32 blk_start, u32 blk_count, void *data)
{
	u8 *src = data;
	u32 n;
	long ret;

	if (!mmc) {
		gecko_printf("sdmmc: WRITE: no card inserted.\n");
		return -1;
	}

	if (newCard) {
		gecko_printf("sdmmc: new card inserted but not acknowledged yet.\n");
		return -1;
	}

	while (blk_count) {
		n = blk_count < MAX_BLOCKS_PER_CMD ? blk_count : MAX_BLOCKS_PER_CMD;

		dc_flushrange(src, n * SDMMC_DEFAULT_BLOCKLEN);
		ahb_flush_to(AHB_SDHC);
		ret = mmc_block_write(mmc, blk_start, n, src, (uintptr_t)src, NULL, NULL);
		if (ret != (long)(n * SDMMC_DEFAULT_BLOCKLEN)) {
			gecko_printf("sdmmc: write of %u blocks at %u failed with %d\n", n, blk_start, (int)ret);
			return -1;
		}

		blk_start += n;
		blk_count -= n;
		src += n * SDMMC_DEFAULT_BLOCKLEN;
	}

	return 0;
}

int sdmmc_get_sectors(void)
{
	if (!mmc) {
		gecko_printf("sdmmc: no card inserted.\n");
		return -1;
	}

	if (newCard) {
		gecko_printf("sdmmc: new card inserted but not acknowledged yet.\n");
		return -1;
	}

	return (int)numSectors;
}

void sdmmc_irq(void)
{
	if (sdhcReady)
		sdio_handle_irq(&sdio, 0);
}

void sdmmc_init(void)
{
	if (sdhcReady)
		return;

	if (sdhc_init((void *)SDHC_REG_BASE, NULL, 0, &sdio)) {
		gecko_printf("sdmmc: sdhc_init failed\n");
		return;
	}

	sdhcReady = true;
	irq_enable(IRQ_SDHC);
	sdmmc_needs_discover();
}

void sdmmc_exit(void)
{
	if (!sdhcReady)
		return;

	irq_disable(IRQ_SDHC);
	sdhcReady = false;
	/* XXX chip locks up if we don't disable it before reboot. */
	sdio_reset(&sdio);
	sdmmc_drop_card();
}

#ifdef CAN_HAZ_IPC
void sdhc_ipc(volatile ipc_request *req)
{
	switch (req->req) {
	case IPC_SDHC_DISCOVER:
		if (!sdhcReady)
			sdmmc_init();
		else
			sdmmc_needs_discover();
		break;
	case IPC_SDHC_EXIT:
		sdmmc_exit();
		ipc_post(req->code, req->tag, 0);
		break;
	}
}

void sdmmc_ipc(volatile ipc_request *req)
{
	int ret;
	switch (req->req) {
	case IPC_SDMMC_ACK:
		ret = sdmmc_ack_card();
		ipc_post(req->code, req->tag, 1, ret);
		break;
	case IPC_SDMMC_READ:
		ret = sdmmc_read(req->args[0], req->args[1], (void *)req->args[2]);
		dc_flushrange((void *)req->args[2],
				req->args[1]*SDMMC_DEFAULT_BLOCKLEN);
		ipc_post(req->code, req->tag, 1, ret);
		break;
	case IPC_SDMMC_WRITE:
		dc_invalidaterange((void *)req->args[2],
				req->args[1]*SDMMC_DEFAULT_BLOCKLEN);
		ret = sdmmc_write(req->args[0],	req->args[1], (void *)req->args[2]);
		ipc_post(req->code, req->tag, 1, ret);
		break;
	case IPC_SDMMC_STATE:
		ipc_post(req->code, req->tag, 1,
				sdmmc_check_card());
		break;
	case IPC_SDMMC_SIZE:
		ipc_post(req->code, req->tag, 1,
				sdmmc_get_sectors());
		break;
	}
}
#endif
