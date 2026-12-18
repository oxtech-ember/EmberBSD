/*	$NetBSD$	*/

/*-
 * Copyright (c) 2026 The aiBSD contributors
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-2-Clause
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
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/* POSIX wcpcpy, wcpncpy: the wide-character stpcpy and stpncpy. */

#include <sys/cdefs.h>

#include <assert.h>
#include <wchar.h>

wchar_t *
wcpcpy(wchar_t * __restrict d, const wchar_t * __restrict s)
{

	_DIAGASSERT(d != NULL);
	_DIAGASSERT(s != NULL);

	while ((*d = *s++) != L'\0')
		d++;
	return d;
}

/*
 * Copies at most n characters and pads with nulls to n; returns a
 * pointer to the first null written, or d + n if none was.
 */
wchar_t *
wcpncpy(wchar_t * __restrict d, const wchar_t * __restrict s, size_t n)
{
	wchar_t *end;

	_DIAGASSERT(d != NULL || n == 0);
	_DIAGASSERT(s != NULL || n == 0);

	for (; n != 0 && *s != L'\0'; n--)
		*d++ = *s++;
	end = d;
	for (; n != 0; n--)
		*d++ = L'\0';
	return end;
}
