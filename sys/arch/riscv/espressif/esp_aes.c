/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * ESP32-S31 AES accelerator for opencrypto(9): AES-CTR of RFC 3686.
 *
 * The processor writes each counter block to the registers and reads the key
 * stream.  This needs no DMA, no interrupt and no second copy of the data, and
 * most of the time goes to the copies of cryptodev_op().  Register layout:
 * ESP-IDF v6.1, components/soc/esp32s31/register/soc/aes_reg.h (Apache-2.0 OR
 * MIT).  The hardware has no 192-bit keys.
 */

#include <sys/cdefs.h>
__KERNEL_RCSID(0, "$NetBSD$");

#include <sys/param.h>
#include <sys/bus.h>
#include <sys/device.h>
#include <sys/mbuf.h>
#include <sys/mutex.h>
#include <sys/systm.h>

#include <opencrypto/cryptodev.h>
#include <opencrypto/xform.h>

#include <dev/fdt/fdtvar.h>
#include <dev/fdt/syscon.h>

#define AES_KEY(n)		(0x00 + 4 * (n))
#define AES_TEXT_IN(n)		(0x20 + 4 * (n))
#define AES_TEXT_OUT(n)		(0x30 + 4 * (n))
#define AES_MODE		0x40
#define  AES_MODE_ENC128	0
#define  AES_MODE_ENC256	2
#define AES_TRIGGER		0x48
#define AES_STATE		0x4c
#define AES_DMA_ENABLE		0x90

#define CLKRST_CRYPTO_CTRL0	0x58
#define  CRYPTO_SYS_CLK		__BIT(0)
#define  CRYPTO_RST		__BIT(1)
#define  CRYPTO_AES_CLK		__BIT(4)
#define  CRYPTO_AES_RST		__BIT(5)
#define  CRYPTO_DS_RST		__BIT(11)

#define ESPAES_SESSIONS		32
/* The lock is a spin lock, so release it after this many bytes. */
#define ESPAES_CHUNK		256

struct espaes_session {
	uint32_t	key[8];
	uint32_t	nonce;
	u_int		keywords;	/* 0: free */
};

struct espaes_softc {
	bus_space_tag_t		sc_bst;
	bus_space_handle_t	sc_bsh;
	int32_t			sc_cid;
	kmutex_t		sc_lock;	/* registers and sessions */
	struct espaes_session	sc_sessions[ESPAES_SESSIONS];
};

#define AES_READ(sc, reg) \
	bus_space_read_4((sc)->sc_bst, (sc)->sc_bsh, (reg))
#define AES_WRITE(sc, reg, val) \
	bus_space_write_4((sc)->sc_bst, (sc)->sc_bsh, (reg), (val))

static int	espaes_match(device_t, cfdata_t, void *);
static void	espaes_attach(device_t, device_t, void *);

CFATTACH_DECL_NEW(espaes, sizeof(struct espaes_softc),
    espaes_match, espaes_attach, NULL, NULL);

static const struct device_compatible_entry compat_data[] = {
	{ .compat = "espressif,esp32s31-aes" },
	DEVICE_COMPAT_EOL
};

/* XOR the data with the key stream from the block "count" on. */
static int
espaes_ctr(struct espaes_softc *sc, const struct espaes_session *ses,
    const uint32_t iv[2], uint32_t count, uint8_t *buf, size_t len)
{
	uint32_t word;
	u_int tries;

	KASSERT(len % 16 == 0);
	for (u_int i = 0; i < ses->keywords; i++)
		AES_WRITE(sc, AES_KEY(i), ses->key[i]);
	AES_WRITE(sc, AES_MODE,
	    ses->keywords == 8 ? AES_MODE_ENC256 : AES_MODE_ENC128);
	for (; len != 0; len -= 16, count++) {
		AES_WRITE(sc, AES_TEXT_IN(0), ses->nonce);
		AES_WRITE(sc, AES_TEXT_IN(1), iv[0]);
		AES_WRITE(sc, AES_TEXT_IN(2), iv[1]);
		AES_WRITE(sc, AES_TEXT_IN(3), htobe32(count));
		AES_WRITE(sc, AES_TRIGGER, 1);
		for (tries = 0; AES_READ(sc, AES_STATE) != 0; tries++) {
			if (tries == 1000)
				return EIO;
		}
		for (u_int i = 0; i < 4; i++, buf += 4) {
			memcpy(&word, buf, 4);
			word ^= AES_READ(sc, AES_TEXT_OUT(i));
			memcpy(buf, &word, 4);
		}
	}
	return 0;
}

/* Test vector 1 of RFC 3686. */
static bool
espaes_selftest(struct espaes_softc *sc)
{
	static const uint8_t key[] = {
		0xae, 0x68, 0x52, 0xf8, 0x12, 0x10, 0x67, 0xcc,
		0x4b, 0xf7, 0xa5, 0x76, 0x55, 0x77, 0xf3, 0x9e
	}, cipher[] = {
		0xe4, 0x09, 0x5d, 0x4f, 0xb7, 0xa7, 0xb3, 0x79,
		0x2d, 0x61, 0x75, 0xa3, 0x26, 0x13, 0x11, 0xb8
	};
	static const uint32_t iv[2];
	struct espaes_session ses = {
		.keywords = 4,
		.nonce = htobe32(0x30),
	};
	uint8_t text[] = "Single block msg";

	memcpy(ses.key, key, sizeof(key));
	return espaes_ctr(sc, &ses, iv, 1, text, 16) == 0 &&
	    memcmp(text, cipher, sizeof(cipher)) == 0;
}

static int
espaes_newsession(void *arg, uint32_t *sidp, struct cryptoini *cri)
{
	struct espaes_softc * const sc = arg;
	const u_int keywords = cri->cri_klen / 32 - 1;
	int error = ENOSPC;

	if (cri->cri_next != NULL || cri->cri_alg != CRYPTO_AES_CTR ||
	    cri->cri_klen % 32 != 0 || (keywords != 4 && keywords != 8))
		return EINVAL;
	mutex_enter(&sc->sc_lock);
	for (u_int i = 0; i < ESPAES_SESSIONS; i++) {
		struct espaes_session * const ses = &sc->sc_sessions[i];

		if (ses->keywords != 0)
			continue;
		memcpy(ses->key, cri->cri_key, keywords * 4);
		memcpy(&ses->nonce, (const char *)cri->cri_key + keywords * 4,
		    4);
		ses->keywords = keywords;
		*sidp = i;
		error = 0;
		break;
	}
	mutex_exit(&sc->sc_lock);
	return error;
}

static void
espaes_freesession(void *arg, uint64_t tid)
{
	struct espaes_softc * const sc = arg;
	const uint32_t sid = tid & 0xffffffff;

	KASSERT(sid < ESPAES_SESSIONS);
	mutex_enter(&sc->sc_lock);
	explicit_memset(&sc->sc_sessions[sid], 0, sizeof(sc->sc_sessions[sid]));
	mutex_exit(&sc->sc_lock);
}

static int
espaes_crypt(struct espaes_softc *sc, struct cryptop *crp)
{
	const struct cryptodesc * const crd = crp->crp_desc;
	const uint32_t sid = crp->crp_sid & 0xffffffff;
	uint8_t buf[ESPAES_CHUNK];
	uint32_t iv[2], count = 1;
	int done, error = 0, n;

	/* The key is that of the session, and the caller gives the IV. */
	if (crd == NULL || crd->crd_next != NULL || sid >= ESPAES_SESSIONS ||
	    crd->crd_alg != CRYPTO_AES_CTR || crd->crd_len % 16 != 0 ||
	    (crd->crd_flags & CRD_F_IV_EXPLICIT) == 0 ||
	    (crd->crd_flags & CRD_F_IV_PRESENT) == 0)
		return EINVAL;
	memcpy(iv, crd->crd_iv, sizeof(iv));
	for (done = 0; done < crd->crd_len; done += n, count += n / 16) {
		const int off = crd->crd_skip + done;

		n = MIN(crd->crd_len - done, sizeof(buf));
		if (crp->crp_flags & CRYPTO_F_IMBUF)
			m_copydata(crp->crp_buf, off, n, buf);
		else if (crp->crp_flags & CRYPTO_F_IOV)
			cuio_copydata(crp->crp_buf, off, n, buf);
		else
			memcpy(buf, (char *)crp->crp_buf + off, n);

		mutex_enter(&sc->sc_lock);
		error = espaes_ctr(sc, &sc->sc_sessions[sid], iv, count, buf,
		    n);
		mutex_exit(&sc->sc_lock);
		if (error != 0)
			break;

		if (crp->crp_flags & CRYPTO_F_IMBUF)
			m_copyback(crp->crp_buf, off, n, buf);
		else if (crp->crp_flags & CRYPTO_F_IOV)
			cuio_copyback(crp->crp_buf, off, n, buf);
		else
			memcpy((char *)crp->crp_buf + off, buf, n);
	}
	explicit_memset(buf, 0, sizeof(buf));
	return error;
}

static int
espaes_process(void *arg, struct cryptop *crp, int hint)
{

	crp->crp_etype = espaes_crypt(arg, crp);
	crypto_done(crp);
	return 0;
}

static int
espaes_match(device_t parent, cfdata_t cf, void *aux)
{
	const struct fdt_attach_args * const faa = aux;

	return of_compatible_match(faa->faa_phandle, compat_data);
}

static void
espaes_attach(device_t parent, device_t self, void *aux)
{
	struct espaes_softc * const sc = device_private(self);
	const struct fdt_attach_args * const faa = aux;
	const int phandle = faa->faa_phandle;
	struct syscon *syscon;
	bus_addr_t addr;
	bus_size_t size;
	uint32_t val;

	sc->sc_bst = faa->faa_bst;
	syscon = fdtbus_syscon_acquire(phandle, "espressif,syscon");
	if (syscon == NULL || fdtbus_get_reg(phandle, 0, &addr, &size) != 0 ||
	    bus_space_map(sc->sc_bst, addr, size, 0, &sc->sc_bsh) != 0) {
		aprint_error(": missing registers or clock syscon\n");
		return;
	}
	syscon_lock(syscon);
	/* The resets of the parent and of the signature unit also hold AES. */
	val = syscon_read_4(syscon, CLKRST_CRYPTO_CTRL0) | CRYPTO_SYS_CLK |
	    CRYPTO_AES_CLK;
	val &= ~(CRYPTO_RST | CRYPTO_DS_RST);
	syscon_write_4(syscon, CLKRST_CRYPTO_CTRL0, val | CRYPTO_AES_RST);
	syscon_write_4(syscon, CLKRST_CRYPTO_CTRL0, val & ~CRYPTO_AES_RST);
	syscon_unlock(syscon);
	AES_WRITE(sc, AES_DMA_ENABLE, 0);

	mutex_init(&sc->sc_lock, MUTEX_DEFAULT, IPL_VM);
	if (!espaes_selftest(sc)) {
		aprint_error(": self-test failed\n");
		return;
	}
	sc->sc_cid = crypto_get_driverid(0);
	if (sc->sc_cid < 0 || crypto_register(sc->sc_cid, CRYPTO_AES_CTR, 0, 0,
	    espaes_newsession, espaes_freesession, espaes_process, sc) != 0) {
		aprint_error(": cannot register with opencrypto\n");
		return;
	}
	aprint_naive("\n");
	aprint_normal(": AES-CTR\n");
}
