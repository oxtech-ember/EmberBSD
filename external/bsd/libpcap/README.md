# Native libpcap

The OS library, pcap-config and rpcapd consume the prepared common Ports
`net/libpcap` stable 1.11.1 source selected by `EMBER_LIBPCAP_SOURCE`.
The OS retains its native BPF headers and installation paths.

The former 1.10.5, testing 1.11.0 and 1.10.7 native libraries exported
different private interfaces. The stable 1.11.1 library uses SONAME 13;
consumers of SONAME 10, 11 or 12 must be rebuilt. The upstream public remote entry path remains
available; the old unreferenced private `rpcap_create` backend is not kept.
The stable matching range of `sys/net/dlt.h` ends at DLT 305 as in 1.11.1.
