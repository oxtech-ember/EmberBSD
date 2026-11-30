# AIC8800D80 external SAE

The AIC SDIO path uses the existing EmberBSD external-SAE interface and
upstream wpa_supplicant 2.11. Authentication and the four-way handshake stay
in userspace. Firmware handles association, CCMP and protected management
frames. This implementation targets firmware 0x06090101 with its MFP feature
bit; other firmware revisions do not advertise SAE until separately checked.

## Current boundary

The station path accepts SAE, CCMP and required PMF with BIP-CMAC-128.
The firmware key command has no initial IGTK packet-number field. The
legacy client therefore rejects a nonzero initial IPN instead of silently
losing the replay boundary. A separate [fixed-image extension](aicwf-firmware-bip.md)
has a hash-bound WLAN loader and a private initial-IPN wire contract. Its
finite CPU qualification is separate from physical acceptance, which remains
pending. Legacy images cannot
complete networks or rekeys that supply such an IPN. On a physical Zero 3W,
required PMF negotiation, SAE/H2E,
IGTK installation and bidirectional traffic pass with an accepted initial IPN.
A separate [VHT80 trial](aicwf-vht.md#physical-vht80-check) reproduces the
nonzero-IPN failure after successful H2E authentication. Management-frame forgery
and replay injection remain untested; this is not a WPA3 certification claim.

SAE configuration is privileged. A generation and peer bind commands to one
association. Authentication frames must have bounded length, the selected
AP's addresses and SAE algorithm; fragments, foreign peers and other frame
types are rejected. An internal lifetime counter also retires queued commands and late replies
after a disconnect or profile change. Firmware response status must be present. External-auth requests accept
the two SAE selector byte orders supported by upstream wpa_supplicant. IGTK hardware
slots are separate from the pairwise-data-key slot.

Use the [SAE profile and client build guide](../../ic/docs/bwfm-sae.md#configuration-and-verification),
substituting `aicwf0` for the interface. Install the matching kernel/modules
and current base wpa_supplicant. Preserve a bootable kernel and a recovery
path before replacing the only network connection. Keep credentials and
unredacted logs outside source control. `vmstat -e` shows the driver's SAE
start, received, sent and rejected counters without displaying credentials.

This SAE path does not add 802.11ax or host AP mode. FT-SAE and FT-PSK
(802.11r over the air) are available on the AIC8800DC U02 only; the D80 does
not complete the FT reassociation (see below).
Host-managed Neighbor Reports and BSS transitions use the separate
[station transport](aicwf-kv.md). VHT80 has a separate WPA2 check. The [Zero 3W board page](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/a733-zero3w/README.md)
records actual physical results separately.
See the [VHT80 and roaming status](aicwf-vht.md) for the `11ac/k/v 1x1 80 MHz` target.

## Band steering and acceptance

A successful SAE handshake does not prove sustained data traffic. A mesh AP
can remove a 2.4 GHz station under its band-steering policy while the client
still reports `COMPLETED`. Compare the AP log with host-side SSH and packet
checks before attributing that failure to SAE or the kernel. In the physical
Zero 3W trial, the AP explicitly prohibited 2.4 GHz about a minute after joining;
the same policy removed WPA2 and WPA3 associations.

Before the SA Query fix, the driver received unprotected deauthentication
frames without notifying the supplicant, and firmware sent no disconnect
indication. The 2026-10-09 physical acceptance now confirms a protected
query/response and automatic recovery from reason-6 state mismatch.
A separate host verified an 8 MiB transfer each way after recovery, before
any fallback service restart. Recovery interrupted traffic for about
40 seconds in that trial; it was not a seamless handover. The
[board evidence](https://github.com/oxtech-ember/EmberBSD-DevBoards/blob/main/boards/a733-zero3w/README.md)
records the exact bundle and test boundary.

The host path now passes peer-validated unprotected deauthentication and
disassociation reasons 6/7 to upstream wpa_supplicant's SA Query state
machine. Such a frame starts a protected liveness check; it does not directly
terminate the association. Only the current peer and association can send or
receive SA Query frames. Firmware encrypts requests with the installed PTK.
Received responses require successful firmware CCMP/key status, matching
addresses and a fresh management packet number. Reinstalling an unchanged
PTK preserves the firmware transmit counter and the host replay boundary.
The supplicant verifies the transaction ID and reconnects on query timeout.

Firmware remains responsible for CCMP integrity verification. The host's
status/replay contracts do not substitute for forged-frame injection over
the air. The current interface supports the minimal SA Query exchange;
operating-channel validation (OCV) is not provided.

Diagnostic builds expose management-frame type, flags, length and hardware
status through `sysctl -w net.link.ieee80211.vap0.debug=524288` (verify that
`vap0.parent` is the intended interface). No frame body or key is logged.
Restore the previous debug value after the trial.

Do not pin the client to a BSSID that the AP's policy forbids. For a network
that requires 5 GHz, set the network profile's `freq_list` to its allowed
5 GHz frequencies, without a BSSID lock. Other network profiles can retain
2.4 GHz support. `freq_list` restricts candidate APs; it is not a preference
with a 2.4 GHz fallback. Preserve another profile if that fallback is needed.

When testing the only network interface, keep the recovery timer armed until
a separate host confirms SSH and bidirectional traffic after the operation.
A single successful gateway ping immediately after association is insufficient.

## Checks

```sh
sh ember/tests/aicwf-sae.sh
sh ember/tests/aicwf-scan.sh
sh ember/tests/aicwf-scan-channel.sh
sh ember/tests/aicwf-flow-control.sh
sh ember/tests/aicwf-command.sh
sh ember/tests/aicwf-sae-lifetime.sh
sh ember/tests/aicwf-sae-event.sh
sh ember/tests/aicwf-pmf.sh
sh ember/tests/aicwf-pmf-key.sh
sh ember/tests/aicwf-pmf-transport.sh
```

The first runs bounded AIC request/frame/IGTK checks and the shared RSN
security checks also used by bwfm. The extracted-function regressions cover
connected scans, adjacent-channel beacons, the D80 free-buffer register,
short command replies, stale commands and confirmations,
CONFIGURE during requested leave, and allocation failure in SAE events.
The PMF contracts cover peer/length/protection checks, packet-number replay,
key confirmation and retirement, duplicate PTK installation, allocation
failure and actual RX/TX forwarding. The key-task regression also checks
that callbacks under a net80211 spin lock never acquire an adaptive mutex.
For a live ABI check, build
`ember/tools/bwfm-sae-ioctl.c` with the current net80211 headers and run it as
root with `aicwf0`, with the supplicant stopped and recovery arranged.
It checks lengths, version/reserved fields, stale authorization and denial
of unprivileged configuration. Its historical filename does not restrict
the driver being tested.

For a positive on-air SA Query probe, build against current EmberBSD headers:

```sh
cc -O2 -Wall -Wextra -Werror ember/tools/aicwf-sa-query.c -o aicwf-sa-query
# First terminal, on the device, as root:
./aicwf-sa-query aicwf0
# Second terminal, after the probe reports that it is listening:
wpa_cli -i aicwf0 reassociate
```

The probe observes the new SAE generation, sends a protected query and
requires the matching response within 60 seconds. It changes no profile.
Reassociation interrupts traffic; arrange recovery first on Wi-Fi-only
boards. This positive probe does not exercise timeout recovery or RF forgery.

## Link-liveness watchdog

A mesh AP steers bands and may drop a silently idle station without any
deauthentication the firmware would report as SM_DISCONNECT_IND. The driver
now stamps the tick counter on every received frame, beacons included, and a
2-second callout checks the stamp while the driver believes it is associated.
After two consecutive silent checks (10 seconds without any frame from the
air - about a hundred lost beacons) the watchdog tears the firmware
association down through the ordinary SM_DISCONNECT_REQ path and returns
net80211 to scan, which re-associates through the same SAE/PMF supplicant
path as a fresh join. The firmware's own MM_CONNECTION_LOSS_IND (0x0043)
routes to the same teardown, and the AP-mode UAPSD housekeeping request
ME_TRAFFIC_IND_REQ (0x140b) is now recognized and ignored quietly instead of
logging as an unexpected message.

Recovery interrupts traffic for the rescan duration (observed around ten
seconds); it does not require userland. The watchdog never fires while the
driver is not associated, and a single in-flight work item bounds the
teardown. Queued recovery records the association lifetime. A stale work item
cannot tear down a replacement association.
Run `sh ember/tests/aicwf-alive.sh` for the decision math,
miss accounting and single-flight checks.

## 802.11r FT-SAE and FT-PSK

The host test calls the upstream hostap FT-SAE key derivation functions.
It checks PMK-R0, PMK-R1 and both names against synthetic known answers.
Run `sh ember/tests/aicwf-ft.sh` with the in-tree hostap source, or set
`EMBER_WPA_SOURCE` to the prepared Ports source. `CC` selects the host compiler.
`sh ember/tests/aicwf-ft-ies.sh` checks the kernel element and frame checks.

The AIC8800DC U02 advertises `IEEE80211_SAE_CAP_FT` (attach prints
`FT-SAE`). Other firmware does not, so the supplicant filters FT key
management out for them. The firmware cannot send FT authentication itself:
the vendor FT IE update callback is empty and `SM_FT_AUTH_RSP` does not change
the reassociation elements. A reassociation with authentication type 2 skips
authentication, sends the connect request elements and appends its own MDE.
The transition therefore runs as follows:

1. Before a reassociation within the mobility domain, the supplicant passes
   the FT authentication request (RSN with one PMK-R0 name, MDE, FTE) with
   `IEEE80211_SAE_FT_IES`. The kernel accepts it only while associated.
2. The join starts as an ordinary SAE join. The firmware raises external
   authentication; the supplicant sends the FT authentication request as
   `TX_FRAME` and receives the target's response as `RX_FRAME`.
3. After a successful response the supplicant passes the reassociation
   elements with `FT_IES`. The kernel abandons the external authentication,
   ignores its failure report, and sends a type 2 connect request with those
   elements, without the MDE and with the RSNX element of the original
   request, because the FTE MIC covers RSNXE.
4. The connect indication completes the transition. Key installation is
   refused until then; the supplicant installs the FT keys afterwards, with
   no four-way handshake.

If the target refuses FT authentication, the supplicant reports the status and
falls back to a full association.

The D80 firmware 0x06090101 takes the same FT authentication: the target
answers with status 0. It then acknowledges the abandoned authentication and
the type 2 connect request, but sends no reassociation and reports no result,
also with a disconnect before the request, a pause, the MDE kept or the
reassociation flag cleared. A type 2 request without the abandonment is
refused as busy. The D80 therefore does not advertise `CAP_FT`.

FT-PSK uses the same transition. The supplicant configures the channel with
`IEEE80211_SAE_MODE_FT_PSK`, which only a driver with `CAP_FT` accepts. Joins
then use the WPA2 path with open authentication; the RSN element must name
FT-PSK with CCMP and no PMF, like the WPA2 profile. Only an FT transition
starts as an SAE join, because only SAE makes the firmware ask for external
authentication. In this mode the channel carries FT authentication frames and
a failure status, and nothing else. A mesh controller must share FT keys
between nodes (Keenetic: `ft iapp key`); otherwise the target answers status 53.
Route messages longer than an mbuf use a cluster: an FT response did not fit
in a plain mbuf, and its PMK-R0 name was overwritten.

## Host-managed 802.11k/v boundary

The [AIC station transport](aicwf-kv.md) connects actual association IEs,
firmware TX confirmations and connected scans to the common BSD client.
Its software checks do not establish on-air acceptance.
The initial IGTK IPN restriction above also applies to protected k/v.
The independent [BIP verifier](aicwf-bip.md) is not integrated into the driver.

## Protocol provenance

The wire layout was inspected in Radxa's AIC8800 SDIO driver at revision
[`d13d07963cd15d731e2895e8288a04cca6152ac9`](https://github.com/radxa-pkg/aic8800/tree/d13d07963cd15d731e2895e8288a04cca6152ac9/src/SDIO/driver_fw/driver/aic8800/aic8800_fdrv):
`lmac_msg.h`, `lmac_mac.h`, `rwnx_msg_tx.c`, `rwnx_msg_rx.c`, `rwnx_tx.c`,
`rwnx_rx.c`, `rwnx_rx.h` and `aicwf_sdio.c`. The BSD implementation uses those protocol facts; it does
not import the GPL Linux driver. Keep the vendor firmware's redistribution
terms separate from the host driver's licence.
