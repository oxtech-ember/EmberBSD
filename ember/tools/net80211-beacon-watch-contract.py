#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Extract the station link watch and the rtw88 beacon deadline."""
import pathlib
import re
import sys

src, out = map(pathlib.Path, sys.argv[1:])
proto = (src / "sys/net80211/ieee80211_proto.c").read_text()
policy = (src / "sys/dev/ic/rtw88_net_policy.c").read_text()
inp = (src / "sys/net80211/ieee80211_input.c").read_text()


def body(text, name, kind):
    found = re.search(r"^%s\(.*?^}\n" % name, text, re.M | re.S)
    assert found, name
    return kind + "\n" + found.group()


start = proto.index("#define\tIEEE80211_BEACON_MAX_GAP_MS")
end = proto.index("void\nieee80211_beacon_miss(")
(out / "watch.inc").write_text(
    proto[start:end] + body(proto, "ieee80211_beacon_miss", "void"))
# The reset of ieee80211_newstate that starts a stay in RUN.
reset = re.search(r"^\tif \(ostate != IEEE80211_S_RUN \|\| nstate != "
                  r"IEEE80211_S_RUN\) \{\n.*?^\t}\n", proto, re.M | re.S)
assert reset, "RUN reset"
(out / "reset.inc").write_text(reset.group())
(out / "detach.inc").write_text(re.search(
    r"^\tif \(ic->ic_probe_wq != NULL\) \{\n.*?^\t}\n", proto,
    re.M | re.S).group())
(out / "policy.inc").write_text("".join(
    body(policy, "rtw88_net_beacon_" + name, "static int")
    for name in ("start", "note", "poll")))

# Only a frame that passed the cipher may move the deadline.
block = re.search(r"\tif \(key != NULL\) \{\n\t\tif \(!ieee80211_crypto_demic"
                  r".*?\n\t\}\n", inp, re.S)
assert block and "ieee80211_bss_data(ic, wh);" in block.group()
assert inp.count("ieee80211_bss_data(") == 1
assert inp.count("ieee80211_bss_beacon(ic, wh, subtype);") == 1
# Only the call of the adapter creates the thread and sets the probe count.
assert proto.count("workqueue_create(") == 1
assert "workqueue_create" in body(proto, "ieee80211_link_watch_enable", "void")
assert "ieee80211_link_watch_enable(ic, 5);" in (
    src / "sys/dev/ic/rtw88_net.c").read_text()
