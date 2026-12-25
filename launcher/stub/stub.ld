/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Play's stub, at STUB_ADDR (the Makefile's --defsym), _start first. */
OUTPUT_ARCH(powerpc:common)
ENTRY(_start)
SECTIONS
{
	. = STUB_ADDR;
	.text : { *(.text.start) *(.text*) }
	.rodata : { *(.rodata*) }
	.data : { *(.data*) *(.sdata*) }
	.bss : { *(.bss*) *(.sbss*) *(COMMON) }
	/DISCARD/ : { *(.comment) *(.eh_frame) }
}
