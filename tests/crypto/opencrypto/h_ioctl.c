/*	$NetBSD: h_ioctl.c,v 1.6 2023/08/05 13:29:57 riastradh Exp $	*/

/*-
 * Copyright (c) 2017 Internet Initiative Japan Inc.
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
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/errno.h>
#include <sys/ioctl.h>
#include <sys/sysctl.h>

#include <crypto/cryptodev.h>

/* copy from h_aescbc.c */
#define AES_KEY_LEN 16
unsigned char aes_key[AES_KEY_LEN] =
{ 0x06, 0xa9, 0x21, 0x40, 0x36, 0xb8, 0xa1, 0x5b,
  0x51, 0x2e, 0x03, 0xd5, 0x34, 0x12, 0x00, 0x06, };

#define AES_IV_LEN 16
unsigned char aes_iv[AES_IV_LEN] =
{ 0x3d, 0xaf, 0xba, 0x42, 0x9d, 0x9e, 0xb4, 0x30,
  0xb4, 0x22, 0xda, 0x80, 0x2c, 0x9f, 0xac, 0x41, };

#define AES_PLAINTX_LEN 64
unsigned char aes_plaintx[AES_PLAINTX_LEN] = "Single block msg";

#define AES_CIPHER_LEN 64
unsigned char aes_cipher[AES_CIPHER_LEN] =
{ 0xe3, 0x53, 0x77, 0x9c, 0x10, 0x79, 0xae, 0xb8,
  0x27, 0x08, 0x94, 0x2d, 0xbe, 0x77, 0x18, 0x1a, };

#define COUNT 2

static int
wait_for_read(int fd)
{
	struct pollfd pfd = { .fd = fd, .events = POLLIN };
	int nfd;

	nfd = poll(&pfd, 1, 5000);
	if (nfd == -1) {
		warn("failed: poll");
		return -1;
	}
	if (nfd == 0) {
		warnx("failed: timeout");
		errno = ETIMEDOUT;
		return -1;
	}
	if (nfd != 1 || (pfd.revents & POLLIN) == 0) {
		warnx("failed: invalid poll: %d", nfd);
		errno = EIO;
		return -1;
	}
	return 0;
}

/*
 * CRIOGET is deprecated.
 */

/*
 * CIOCNGSESSION
 * Hmm, who uses? (1)
 */
static int
test_ngsession(int fd)
{
	int ret;
	struct crypt_sgop sg;
	struct session_n_op css[COUNT];

	for (size_t i = 0; i < COUNT; i++) {
		struct session_n_op *cs = &css[i];

		memset(cs, 0, sizeof(*cs));
		cs->cipher = CRYPTO_AES_CBC;
		cs->keylen = AES_KEY_LEN;
		cs->key = __UNCONST(&aes_key);
	}
	memset(&sg, 0, sizeof(sg));
	sg.count = COUNT;
	sg.sessions = css;

	ret = ioctl(fd, CIOCNGSESSION, &sg);
	if (ret < 0)
		warn("failed: CIOCNGSESSION");

	return ret;
}

/*
 * CIOCNFSESSION
 * Hmm, who uses? (2)
 */
static int
test_nfsession(int fd)
{
	int ret;
	struct crypt_sfop sf;
	u_int32_t sids[COUNT];

	memset(sids, 0, sizeof(sids));
	memset(&sf, 0, sizeof(sf));
	sf.count = COUNT;
	sf.sesid = sids;

	ret = ioctl(fd, CIOCNFSESSION, &sf);
	if (ret < 0)
		warn("failed: CIOCNFSESSION");

	return ret;
}

/*
 * CIOCNCRYPTM
 * Hmm, who uses? (3)
 */
static int
test_ncryptm(int fd)
{
	int ret;
	struct crypt_mop mop;
	struct crypt_n_op css[COUNT];

	for (size_t i = 0; i < COUNT; i++) {
		struct crypt_n_op *cs;
		cs = &css[i];

		memset(cs, 0, sizeof(*cs));
		cs->ses = 0; /* session id */
		cs->op = COP_ENCRYPT;
		/* XXX */
	}

	memset(&mop, 0, sizeof(mop));
	mop.count = COUNT;
	mop.reqs = css;

	ret = ioctl(fd, CIOCNCRYPTM, &mop);
	if (ret < 0)
		warn("failed: CIOCNCRYPTM");

	return ret;
}

/*
 * CIOCNCRYPTRETM
 * Hmm, who uses? (4)
 */
static int
test_ncryptretm(int fd)
{
	int ret;
	struct session_op cs;

	struct crypt_mop mop;
	struct crypt_n_op cnos[COUNT];
	unsigned char cno_dst[COUNT][AES_CIPHER_LEN];
	struct cryptret cret;
	struct crypt_result crs[COUNT];

	memset(&cs, 0, sizeof(cs));
	cs.cipher = CRYPTO_AES_CBC;
	cs.keylen = AES_KEY_LEN;
	cs.key = __UNCONST(&aes_key);
	ret = ioctl(fd, CIOCGSESSION, &cs);
	if (ret < 0) {
		warn("failed: CIOCGSESSION");
		return ret;
	}

	for (size_t i = 0; i < COUNT; i++) {
		struct crypt_n_op *cno = &cnos[i];

		memset(cno, 0, sizeof(*cno));
		cno->ses = cs.ses;
		cno->op = COP_ENCRYPT;
		cno->len = AES_PLAINTX_LEN;
		cno->src = aes_plaintx;
		cno->dst_len = AES_CIPHER_LEN;
		cno->dst = cno_dst[i];
	}

	memset(&mop, 0, sizeof(mop));
	mop.count = COUNT;
	mop.reqs = cnos;
	ret = ioctl(fd, CIOCNCRYPTM, &mop);
	if (ret < 0) {
		warn("failed: CIOCNCRYPTM");
		return ret;
	}

	for (size_t i = 0; i < COUNT; i++) {
		struct crypt_result *cr = &crs[i];

		memset(cr, 0, sizeof(*cr));
		cr->reqid = cnos[i].reqid;
	}

	memset(&cret, 0, sizeof(cret));
	cret.count = COUNT;
	cret.results = crs;
	ret = ioctl(fd, CIOCNCRYPTRETM, &cret);
	if (ret < 0) {
		if (errno != EINPROGRESS) {
			warn("failed: CIOCNCRYPTRETM");
			return ret;
		}

		ret = wait_for_read(fd);
		if (ret < 0)
			return ret;

		cret.count = COUNT;
		cret.results = crs;
		ret = ioctl(fd, CIOCNCRYPTRETM, &cret);
		if (ret < 0) {
			warn("failed: CIOCNCRYPTRET");
			return ret;
		}
	}

	return ret;
}

/*
 * CIOCNCRYPTRET
 * Hmm, who uses? (5)
 */
/* test when it does not request yet. */
static int
test_ncryptret_noent(int fd)
{
	int ret;
	struct crypt_result cr;

	memset(&cr, 0, sizeof(cr));

	ret = ioctl(fd, CIOCNCRYPTRET, &cr);
	if (ret == 0) {
		warn("failed: CIOCNCRYPTRET unexpected success when no entry");
		ret = -1;
	} else if (errno == EINPROGRESS) {
		/* expected fail */
		ret = 0;
	}

	return ret;
}

static int
test_ncryptret_ent(int fd)
{
	int ret;
	struct session_op cs;

	struct crypt_mop mop;
	struct crypt_n_op cno;
	unsigned char cno_dst[AES_CIPHER_LEN];

	struct crypt_result cr;

	memset(&cs, 0, sizeof(cs));
	cs.cipher = CRYPTO_AES_CBC;
	cs.keylen = AES_KEY_LEN;
	cs.key = __UNCONST(&aes_key);
	ret = ioctl(fd, CIOCGSESSION, &cs);
	if (ret < 0) {
		warn("failed: CIOCGSESSION");
		return ret;
	}

	memset(&cno, 0, sizeof(cno));
	cno.ses = cs.ses;
	cno.op = COP_ENCRYPT;
	cno.len = AES_PLAINTX_LEN;
	cno.src = aes_plaintx;
	cno.dst_len = AES_CIPHER_LEN;
	cno.dst = cno_dst;

	memset(&mop, 0, sizeof(mop));
	mop.count = 1;
	mop.reqs = &cno;
	ret = ioctl(fd, CIOCNCRYPTM, &mop);
	if (ret < 0) {
		warn("failed: CIOCNCRYPTM");
		return ret;
	}

	memset(&cr, 0, sizeof(cr));
	cr.reqid = cno.reqid;

	ret = ioctl(fd, CIOCNCRYPTRET, &cr);
	if (ret < 0) {
		if (errno != EINPROGRESS) {
			warn("failed: CIOCNCRYPTRET");
			return ret;
		}

		ret = wait_for_read(fd);
		if (ret < 0)
			return ret;
		ret = ioctl(fd, CIOCNCRYPTRET, &cr);
		if (ret < 0) {
			warn("failed: CIOCNCRYPTRET");
			return ret;
		}
		return 0;
	}

	return ret;
}

static int
test_ncryptret(int fd)
{
	int ret;

	ret = test_ncryptret_noent(fd);
	if (ret < 0)
		return ret;

	ret = test_ncryptret_ent(fd);
	if (ret < 0)
		return ret;

	return ret;
}

/*
 * CIOCASYMFEAT
 */
static int
set_userasymcrypto(int new, int *old)
{
	int ret;

	ret = sysctlbyname("kern.userasymcrypto", NULL, NULL, &new, sizeof(new));
	if (ret < 0) {
		warn("failed: kern.userasymcrypto=%d", new);
		return ret;
	}

	if (old != NULL)
		*old = new;

	return ret;
}

static int
test_asymfeat_each(int fd, u_int32_t *asymfeat, int userasym)
{
	int ret;

	ret = ioctl(fd, CIOCASYMFEAT, asymfeat);
	if (ret < 0)
		warn("failed: CIOCASYMFEAT when userasym=%d", userasym);

	return ret;
}

static int
test_asymfeat(int fd)
{
	int ret, new, orig;
	u_int32_t asymfeat = 0;

	/* test for kern.userasymcrypto=1 */
	new = 1;
	ret = set_userasymcrypto(new, &orig);
	if (ret < 0)
		return ret;
	ret = test_asymfeat_each(fd, &asymfeat, new);
	if (ret < 0)
		return ret;

	/* test for kern.userasymcrypto=0 */
	new = 0;
	ret = set_userasymcrypto(new, NULL);
	if (ret < 0)
		return ret;
	ret = test_asymfeat_each(fd, &asymfeat, new);
	if (ret < 0)
		return ret;

	/* cleanup */
	ret = set_userasymcrypto(orig, NULL);
	if (ret < 0)
		warnx("failed: cleanup kern.userasymcrypto");

	return ret;
}

/*
 * Requests that have failed, or whose results nobody reads.  The kernel
 * once looped, used a request twice, or kept it after the close.
 */
#define CTR_KEY_LEN	(AES_KEY_LEN + 4)	/* with the nonce */

static int
open_ctr(uint32_t *ses)
{
	static unsigned char key[CTR_KEY_LEN];
	struct session_op cs;
	int fd;

	fd = open("/dev/crypto", O_RDWR);
	if (fd < 0)
		err(1, "open");
	memset(&cs, 0, sizeof(cs));
	cs.cipher = CRYPTO_AES_CTR;
	cs.keylen = sizeof(key);
	cs.key = key;
	if (ioctl(fd, CIOCGSESSION, &cs) < 0)
		err(1, "failed: CIOCGSESSION for AES-CTR");
	*ses = cs.ses;
	return fd;
}

static void
fill_ctr(struct crypt_n_op *cno, uint32_t ses)
{
	static unsigned char iv[8];

	memset(cno, 0, sizeof(*cno));
	cno->ses = ses;
	cno->op = COP_ENCRYPT;
	cno->len = AES_PLAINTX_LEN;
	cno->src = aes_plaintx;
	cno->iv = iv;
}

static void
collect(int fd, size_t want)
{
	struct crypt_result crs[COUNT + 1];
	struct cryptret cret;

	memset(crs, 0, sizeof(crs));
	cret.count = COUNT + 1;
	cret.results = crs;
	if (want != 0 && wait_for_read(fd) < 0)
		exit(1);
	if (ioctl(fd, CIOCNCRYPTRETM, &cret) < 0)
		err(1, "failed: CIOCNCRYPTRETM");
	if (cret.count != want)
		errx(1, "%zu results and not %zu", cret.count, want);
	for (size_t i = 0; i < want; i++)
		if (crs[i].status != 0)
			errx(1, "result %zu: status %d", i, crs[i].status);
}

static void
test_failed_requests(void)
{
	struct crypt_n_op cnos[COUNT];
	struct crypt_mop mop = { .count = COUNT, .reqs = cnos };
	struct crypt_result cr;
	uint32_t ses;
	int fd;

	fd = open_ctr(&ses);
	/* No request at all. */
	collect(fd, 0);
	/* A good request, then a session that does not exist. */
	fill_ctr(&cnos[0], ses);
	fill_ctr(&cnos[1], ses + 100);
	if (ioctl(fd, CIOCNCRYPTM, &mop) < 0)
		err(1, "failed: CIOCNCRYPTM");
	if (cnos[0].status != 0 || cnos[1].status != EINVAL)
		errx(1, "status %d and %d", cnos[0].status, cnos[1].status);
	collect(fd, 1);
	collect(fd, 0);
	/* One result by its number. */
	mop.count = 1;
	if (ioctl(fd, CIOCNCRYPTM, &mop) < 0)
		err(1, "failed: CIOCNCRYPTM");
	memset(&cr, 0, sizeof(cr));
	cr.reqid = cnos[0].reqid;
	if (wait_for_read(fd) < 0)
		exit(1);
	if (ioctl(fd, CIOCNCRYPTRET, &cr) < 0)
		err(1, "failed: CIOCNCRYPTRET");
	if (cr.status != 0)
		errx(1, "CIOCNCRYPTRET: status %d", cr.status);
	mop.count = COUNT;
	/* Results that nobody reads. */
	fill_ctr(&cnos[1], ses);
	if (ioctl(fd, CIOCNCRYPTM, &mop) < 0)
		err(1, "failed: CIOCNCRYPTM");
	close(fd);
}

static void
test_key_requests(void)
{
	unsigned char buf[16] = { 1 };
	struct crypt_kop kop;
	struct crypt_n_kop nkop;
	struct crypt_mkop mkop = { .count = 1, .reqs = &nkop };
	int fd;

	fd = open("/dev/crypto", O_RDWR);
	if (fd < 0)
		err(1, "open");
	memset(&kop, 0, sizeof(kop));
	kop.crk_op = CRK_MOD_EXP;
	kop.crk_iparams = 3;
	kop.crk_oparams = 1;
	for (size_t i = 0; i < 4; i++) {
		kop.crk_param[i].crp_p = buf;
		kop.crk_param[i].crp_nbits = 8 * sizeof(buf);
	}
	/* A driver for this operation is not necessary. */
	if (ioctl(fd, CIOCKEY, &kop) < 0 && errno != ENODEV)
		err(1, "failed: CIOCKEY");

	/* Results that nobody reads. */
	memset(&nkop, 0, sizeof(nkop));
	nkop.crk_op = kop.crk_op;
	nkop.crk_iparams = kop.crk_iparams;
	nkop.crk_oparams = kop.crk_oparams;
	memcpy(nkop.crk_param, kop.crk_param, sizeof(nkop.crk_param));
	if (ioctl(fd, CIOCNFKEYM, &mkop) < 0)
		err(1, "failed: CIOCNFKEYM");
	if (nkop.crk_status != 0)
		errx(1, "CIOCNFKEYM: status %u", nkop.crk_status);

	/* A size that no driver can use. */
	kop.crk_param[0].crp_nbits = nkop.crk_param[0].crp_nbits = 0x7ffffff8;
	if (ioctl(fd, CIOCKEY, &kop) == 0 || errno != E2BIG)
		errx(1, "CIOCKEY accepts a very large parameter");
	if (ioctl(fd, CIOCNFKEYM, &mkop) < 0)
		err(1, "failed: CIOCNFKEYM");
	if (nkop.crk_status != E2BIG)
		errx(1, "CIOCNFKEYM accepts a very large parameter");
	close(fd);
}

int
main(void)
{
	int fd, ret;

	test_failed_requests();
	test_key_requests();

	fd = open("/dev/crypto", O_RDWR, 0);
	if (fd < 0)
		err(1, "open");

	ret = test_ngsession(fd);
	if (ret < 0)
		err(1, "test_ngsession");

	ret = test_nfsession(fd);
	if (ret < 0)
		err(1, "test_ngsession");

	ret = test_ncryptm(fd);
	if (ret < 0)
		err(1, "test_ncryptm");

	test_ncryptretm(fd);
	if (ret < 0)
		err(1, "test_ncryptretm");

	ret = test_ncryptret(fd);
	if (ret < 0)
		err(1, "test_ncryptret");

	if (getuid() == 0) {
		ret = test_asymfeat(fd);
		if (ret < 0)
			err(1, "test_asymfeat");
	}

	return 0;
}
