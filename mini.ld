/*
	mini - a Free Software replacement for the Nintendo/BroadOn IOS.
	linker script
	
Copyright (C) 2008, 2009	Hector Martin "marcan" <marcan@marcansoft.com>

# This code is licensed to you under the terms of the GNU GPL, version 2;
# see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
*/

OUTPUT_FORMAT("elf32-bigarm")
OUTPUT_ARCH(arm)
EXTERN(_start)
EXTERN(__ipc_info)
ENTRY(_start)

__stack_size = 0x800;
__irqstack_size = 0x100;
__excstack_size = 0x100;

MEMORY {
	sram		: ORIGIN = 0xffff0000, LENGTH = 64K
	sram2		: ORIGIN = 0xfffe0000, LENGTH = 16K
	pagetable	: ORIGIN = 0xfffe4000, LENGTH = 16K
	mem2		: ORIGIN = 0x10000000, LENGTH = 64M
}

__mem2_area_end = 0x14000000;
/* the .mem2 sections and the IPC pointer, in whole 4 KiB pages; 128 bytes spare for the gaps */
__mem2_area_start = (__mem2_area_end - 4 - 128
	- SIZEOF(.rodata.mem2) - SIZEOF(.data.mem2) - SIZEOF(.bss.mem2)) & ~0xfff;
__mem2_area_size = __mem2_area_end - __mem2_area_start;

__page_table = ORIGIN(pagetable);

SECTIONS
{
	.rodata.mem2 __mem2_area_start :
	{
		*(.rodata.mem2)
		. = ALIGN(4);
	} >mem2

	.data.mem2 :
	{
		*(.data.mem2)
		. = ALIGN(4);
	} >mem2

	.bss.mem2 :
	{
		__bss2_start = . ;
		*(.bss.mem2)
		. = ALIGN(4);
		__bss2_end = . ;
	} >mem2
	ASSERT(__bss2_end <= __mem2_area_end - 4, "MINI's MEM2 data overlaps the IPC pointer")
	
	.ipcinfo __mem2_area_end - 4 :
	{
		LONG(__ipc_info);
	} >mem2

	.init :
	{
		*(.init)
		. = ALIGN(4);
	} >sram

	.text :
	{
		*(.text*)
		*(.text.*)
		*(.gnu.warning)
		*(.gnu.linkonce.t*)
		*(.glue_7)
		*(.glue_7t)
		. = ALIGN(4);
	} >sram

	/* work buffers that don't need clearing, in the SRAM left over after the code */
	.sramwork (NOLOAD) :
	{
		. = ALIGN(32);
		*(.bss.sramwork)
		. = ALIGN(128);
	} >sram

	/*
	 * boot2's buffers share SRAM with the suspend save buffer, as they're never
	 * in use at the same time. AT>sram on .sramtop keeps its load address real.
	 */
	OVERLAY :
	{
		.sramsave { *(.bss.sramsave) }
		.sramshared { *(.bss.sramshared) }
	} >sram

	/* buffers that don't need clearing, kept below the IOS flags at 0xffffff00 */
	.sramtop (NOLOAD) :
	{
		. = ALIGN(128);
		*(.bss.sramtop)
		. = ALIGN(32);
		__sramtop_end = .;
	} >sram AT>sram
	ASSERT(__sramtop_end <= 0xffffff00, "SRAM_BSS buffers run into the IOS flags at 0xffffff00")

	.rodata :
	{
		*(.rodata)
		*all.rodata*(*)
		*(.roda)
		*(.rodata.*)
		*(.gnu.linkonce.r*)
		. = ALIGN(4);
	} >sram2

	.data :
	{
		*(.data)
		*(.data.*)
		*(.gnu.linkonce.d*)
		. = ALIGN(4);
	} >sram2

	.bss :
	{
		__bss_start = . ;
		*(.dynbss)
		*(.gnu.linkonce.b*)
		*(.bss*)
		*(COMMON)
		. = ALIGN(4);
		__bss_end = . ;
	} >sram2

	.stack :
	{
		. = ALIGN(16);
		__stack_end = .;
		. = . +__stack_size;
		. = ALIGN(16);
		__stack_addr = .;
		__irqstack_end = .;
		. = . +__irqstack_size;
		. = ALIGN(16);
		__irqstack_addr = .;
		__excstack_end = .;
		. = . +__excstack_size;
		. = ALIGN(16);
		__excstack_addr = .;
	} >sram2

	/DISCARD/ :
	{
		*(.ARM.exidx*)
		*(.ARM.extab*)
	}

}


