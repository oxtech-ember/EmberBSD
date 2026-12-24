/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * A static C program never uses its unwind tables, but they are a part of its
 * loaded image: 15 % of the network console-tools for riscv32. The RCS strings
 * of the sources are 1 % more. Use this with -T and --no-eh-frame-hdr.
 */
SECTIONS
{
	/DISCARD/ : {
		*(.eh_frame .eh_frame.* .gcc_except_table .gcc_except_table.*)
		*(.ident)
	}
}
INSERT AFTER .text;
