#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted).
# Exercise the production rule that decides whether a station encrypts an
# EAPOL frame: EAPOL-Key message 4/4 must leave in the clear while the AP
# has not used the new host-based pairwise key (iPhone hotspot).
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
n80211=$here/../../sys/net80211
work=$(mktemp -d "${TMPDIR:-/tmp}/net80211-eapol-protect.XXXXXX")
trap 'rm -rf "$work"' EXIT
awk '
    /^ieee80211_eapol_protect\(/ {print prev; copy=1}
    copy {print}
    copy && /^}/ {exit}
    {prev=$0}
' "$n80211/ieee80211_output.c" > "$work/eapol_protect.inc"
grep -q '^ieee80211_eapol_protect(' "$work/eapol_protect.inc"
# The STA branch of ieee80211_encap() uses the rule.
grep -q 'ieee80211_eapol_protect(key) :' "$n80211/ieee80211_output.c"
# A successful software decrypt marks the key; a failed one does not.
awk '/^ieee80211_crypto_decap\(/,/^}/' "$n80211/ieee80211_crypto.c" |
    tr -d '\t\n' | grep -q 'if (!cip->ic_decap(k, m, hdrlen))return NULL;.*k->wk_flags |= IEEE80211_KEY_RXUSED;return k;'
# RXUSED does not force a new cipher context on a same-cipher reinstall.
grep -q '(key->wk_flags & ~IEEE80211_KEY_RXUSED) != flags' "$n80211/ieee80211_crypto.c"
grep -q 'IEEE80211_KEY_RXUSED' "$n80211/ieee80211_crypto.h"
cat > "$work/check.c" <<'EOC'
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#define IEEE80211_KEY_SWCRYPT	0x10
#define IEEE80211_KEY_RXUSED	0x40
struct ieee80211_cipher { int ic_cipher; };
static const struct ieee80211_cipher none = { 0 }, ccmp = { 3 };
struct ieee80211_key {
	unsigned short wk_flags;
	const struct ieee80211_cipher *wk_cipher;
};
#define IEEE80211_KEY_UNDEFINED(k)	((k).wk_cipher == &none)
#include "eapol_protect.inc"
int
main(void)
{
	struct ieee80211_key k = { 0x03, &none };

	assert(!ieee80211_eapol_protect(&k));		/* no key yet */
	k.wk_cipher = &ccmp;
	assert(ieee80211_eapol_protect(&k));		/* hardware key */
	k.wk_flags |= IEEE80211_KEY_SWCRYPT;
	assert(!ieee80211_eapol_protect(&k));		/* new s/w PTK: msg4 */
	k.wk_flags |= IEEE80211_KEY_RXUSED;
	assert(ieee80211_eapol_protect(&k));		/* AP uses the key */
	printf("net80211-eapol-protect: ok\n");
	return 0;
}
EOC
${CC:-cc} ${CFLAGS:--O2 -g} -std=gnu11 -Wall -Wextra -Werror -UNDEBUG \
    -I "$work" "$work/check.c" -o "$work/check"
"$work/check"
