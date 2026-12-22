/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The EmberBSD Project
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <machine/asm.h>

RCSID("$NetBSD$")

#define	WMASK	(SZREG - 1)
#define	BLOCK	(8 * SZREG)

/* void *memset(void *a0, int a1, size_t a2) */
ENTRY(memset)
	mv	a3, a0			/* keep a0 as the result */
	li	t0, 2 * SZREG
	bltu	a2, t0, 4f

	andi	a1, a1, 0xff		/* repeat the byte in the word */
	slli	t1, a1, 8
	or	a1, a1, t1
	slli	t1, a1, 16
	or	a1, a1, t1
#ifdef _LP64
	slli	t1, a1, 32
	or	a1, a1, t1
#endif

1:	andi	t0, a3, WMASK
	beqz	t0, 2f
	sb	a1, 0(a3)
	addi	a3, a3, 1
	addi	a2, a2, -1
	j	1b

2:	li	t0, BLOCK
	bltu	a2, t0, 3f
1:	REG_S	a1, (0 * SZREG)(a3)
	REG_S	a1, (1 * SZREG)(a3)
	REG_S	a1, (2 * SZREG)(a3)
	REG_S	a1, (3 * SZREG)(a3)
	REG_S	a1, (4 * SZREG)(a3)
	REG_S	a1, (5 * SZREG)(a3)
	REG_S	a1, (6 * SZREG)(a3)
	REG_S	a1, (7 * SZREG)(a3)
	addi	a2, a2, -BLOCK
	addi	a3, a3, BLOCK
	bgeu	a2, t0, 1b

3:	li	t0, SZREG
	bltu	a2, t0, 4f
1:	REG_S	a1, 0(a3)
	addi	a2, a2, -SZREG
	addi	a3, a3, SZREG
	bgeu	a2, t0, 1b

4:	beqz	a2, 6f
	add	a2, a2, a3		/* end of the memory */
5:	sb	a1, 0(a3)
	addi	a3, a3, 1
	bne	a3, a2, 5b
6:	ret
END(memset)
