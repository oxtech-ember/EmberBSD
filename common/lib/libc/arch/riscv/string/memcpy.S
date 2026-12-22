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
#define	WBITS	(SZREG * 8)
#define	BLOCK	(8 * SZREG)

/*
 * void *memcpy(void *a0, const void *a1, size_t a2)
 * void *memmove(void *a0, const void *a1, size_t a2)
 *
 * All loads and stores are aligned.  If the two addresses have a different
 * alignment, each stored word is made from two loaded words.  Each loaded word
 * holds at least one byte of the source, so no access leaves its pages.
 *
 * The forward copy is also correct for memmove() to a lower address: it does
 * not store over a source byte before it loads that byte.
 */
#ifdef MEMMOVE
ENTRY(memmove)
	sub	t0, a0, a1
	bltu	t0, a2, .Lbackward
#else
ENTRY(memcpy)
#endif
	mv	a3, a0			/* keep a0 as the result */
	li	t0, 2 * SZREG
	bltu	a2, t0, .Lbytes

1:	andi	t0, a3, WMASK		/* align the destination */
	beqz	t0, 2f
	lbu	t1, 0(a1)
	addi	a1, a1, 1
	sb	t1, 0(a3)
	addi	a3, a3, 1
	addi	a2, a2, -1
	j	1b

2:	andi	t0, a1, WMASK
	bnez	t0, .Lshift

	li	t0, BLOCK
	bltu	a2, t0, 4f
3:	REG_L	t1, (0 * SZREG)(a1)
	REG_L	t2, (1 * SZREG)(a1)
	REG_L	t3, (2 * SZREG)(a1)
	REG_L	t4, (3 * SZREG)(a1)
	REG_L	t5, (4 * SZREG)(a1)
	REG_L	t6, (5 * SZREG)(a1)
	REG_L	a4, (6 * SZREG)(a1)
	REG_L	a5, (7 * SZREG)(a1)
	addi	a1, a1, BLOCK
	addi	a2, a2, -BLOCK
	REG_S	t1, (0 * SZREG)(a3)
	REG_S	t2, (1 * SZREG)(a3)
	REG_S	t3, (2 * SZREG)(a3)
	REG_S	t4, (3 * SZREG)(a3)
	REG_S	t5, (4 * SZREG)(a3)
	REG_S	t6, (5 * SZREG)(a3)
	REG_S	a4, (6 * SZREG)(a3)
	REG_S	a5, (7 * SZREG)(a3)
	addi	a3, a3, BLOCK
	bgeu	a2, t0, 3b

4:	li	t0, SZREG
	bltu	a2, t0, .Lbytes
5:	REG_L	t1, 0(a1)
	addi	a1, a1, SZREG
	addi	a2, a2, -SZREG
	REG_S	t1, 0(a3)
	addi	a3, a3, SZREG
	bgeu	a2, t0, 5b

.Lbytes:
	beqz	a2, 7f
	add	a2, a2, a1		/* end of the source */
6:	lbu	t1, 0(a1)
	addi	a1, a1, 1
	sb	t1, 0(a3)
	addi	a3, a3, 1
	bne	a1, a2, 6b
7:	ret

	/* t0 is the offset of the source in its word, and is not zero. */
.Lshift:
	sub	a1, a1, t0
	slli	a4, t0, 3		/* bits to drop from the first word */
	li	a5, WBITS
	sub	a5, a5, a4
	REG_L	t1, 0(a1)
	li	t6, 2 * SZREG
	bltu	a2, t6, 2f
1:	REG_L	t2, SZREG(a1)
	REG_L	t3, (2 * SZREG)(a1)
	addi	a1, a1, 2 * SZREG
	addi	a2, a2, -(2 * SZREG)
	srl	t1, t1, a4
	sll	t4, t2, a5
	or	t4, t4, t1
	srl	t2, t2, a4
	sll	t5, t3, a5
	or	t5, t5, t2
	mv	t1, t3
	REG_S	t4, 0(a3)
	REG_S	t5, SZREG(a3)
	addi	a3, a3, 2 * SZREG
	bgeu	a2, t6, 1b
2:	add	a1, a1, t0
	j	.Lbytes

#ifdef MEMMOVE
	/* The destination overlaps the end of the source: copy downwards. */
.Lbackward:
	add	a3, a0, a2
	add	a1, a1, a2
	li	t0, 2 * SZREG
	bltu	a2, t0, .Lbackbytes

1:	andi	t0, a3, WMASK
	beqz	t0, 2f
	lbu	t1, -1(a1)
	addi	a1, a1, -1
	addi	a3, a3, -1
	sb	t1, 0(a3)
	addi	a2, a2, -1
	j	1b

2:	andi	t0, a1, WMASK
	bnez	t0, .Lbackshift

	li	t0, BLOCK
	bltu	a2, t0, 4f
3:	addi	a1, a1, -BLOCK
	addi	a3, a3, -BLOCK
	addi	a2, a2, -BLOCK
	REG_L	t1, (7 * SZREG)(a1)
	REG_L	t2, (6 * SZREG)(a1)
	REG_L	t3, (5 * SZREG)(a1)
	REG_L	t4, (4 * SZREG)(a1)
	REG_L	t5, (3 * SZREG)(a1)
	REG_L	t6, (2 * SZREG)(a1)
	REG_L	a4, (1 * SZREG)(a1)
	REG_L	a5, (0 * SZREG)(a1)
	REG_S	t1, (7 * SZREG)(a3)
	REG_S	t2, (6 * SZREG)(a3)
	REG_S	t3, (5 * SZREG)(a3)
	REG_S	t4, (4 * SZREG)(a3)
	REG_S	t5, (3 * SZREG)(a3)
	REG_S	t6, (2 * SZREG)(a3)
	REG_S	a4, (1 * SZREG)(a3)
	REG_S	a5, (0 * SZREG)(a3)
	bgeu	a2, t0, 3b

4:	li	t0, SZREG
	bltu	a2, t0, .Lbackbytes
5:	addi	a1, a1, -SZREG
	addi	a3, a3, -SZREG
	addi	a2, a2, -SZREG
	REG_L	t1, 0(a1)
	REG_S	t1, 0(a3)
	bgeu	a2, t0, 5b

.Lbackbytes:
	beqz	a2, 7f
6:	lbu	t1, -1(a1)
	addi	a1, a1, -1
	addi	a3, a3, -1
	sb	t1, 0(a3)
	bne	a3, a0, 6b
7:	ret

.Lbackshift:
	sub	a1, a1, t0
	slli	a4, t0, 3
	li	a5, WBITS
	sub	a5, a5, a4
	REG_L	t1, 0(a1)
	li	t6, SZREG
	bltu	a2, t6, 2f
1:	addi	a1, a1, -SZREG
	addi	a3, a3, -SZREG
	addi	a2, a2, -SZREG
	REG_L	t2, 0(a1)
	sll	t1, t1, a5
	srl	t3, t2, a4
	or	t3, t3, t1
	mv	t1, t2
	REG_S	t3, 0(a3)
	bgeu	a2, t6, 1b
2:	add	a1, a1, t0
	j	.Lbackbytes
END(memmove)
#else
END(memcpy)
#endif
