/*	$NetBSD: kmodule,v 1.2 2010/06/01 22:13:30 mjf Exp $	*/

SECTIONS
{
   /* Pre-loaded modules must have merged BSS and data. */
   .data 0 :
   {
     *(.data)
     *(.bss)
     *(.bss.*)
     *(COMMON)
   }
   . = ALIGN(64);	/* COHERENCY_UNIT */
   .data.cacheline_aligned	: { *(.data.cacheline_aligned) }
   . = ALIGN(64);	/* COHERENCY_UNIT */
   .data.read_mostly		: { *(.data.read_mostly) }
   . = ALIGN(64);	/* COHERENCY_UNIT */
   /* Pre-loaded modules do not need the following. */
   .text : { *(.text .text.*) }
   .rodata : { *(.rodata .rodata.*) }
   .data.extra : { *(.data.*) }
   link_set_modules : { KEEP(*(link_set_modules)) }
   link_set_linux_module_param_desc : { KEEP(*(link_set_linux_module_param_desc)) }
   link_set_linux_module_param_info : { KEEP(*(link_set_linux_module_param_info)) }
   /DISCARD/ :
   {
     *(.comment)
   }
}
