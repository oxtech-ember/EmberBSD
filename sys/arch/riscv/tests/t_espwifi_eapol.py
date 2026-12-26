#!/usr/bin/env python3
"""Exercise the actual full-MAC EAPOL-to-Ethernet ingress boundary."""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

if not __debug__:
    sys.exit('this test requires Python assertions enabled')

p=argparse.ArgumentParser();p.add_argument('--cc',required=True)
p.add_argument('--analyze',action='store_true');a=p.parse_args()
s=(Path(__file__).resolve().parents[1]/'espressif/esp_wifi_if.c').read_text()
f=re.search(r'\nint\nespwifi_if_rx_eapol\(.*?\)\n\{.*?\n\}',s,re.S)
closed_generation=re.search(r'\nstatic bool\nespwifi_if_fail_closed_generation\(.*?\)\n\{.*?\n\}',s,re.S)
closed=re.search(r'\nstatic void\nespwifi_if_fail_closed\(.*?\)\n\{.*?\n\}',s,re.S)
assert f and closed_generation
assert closed
code=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define ETHER_ADDR_LEN 6
#define ETHER_HDR_LEN 14
#define ETHERMTU 1500
#define ETHERTYPE_PAE 0x888e
#define IFF_RUNNING 1
#define __UNCONST(p) ((void *)(uintptr_t)(p))
#define ESPWIFI_NET80211_WPA2 1
struct mbuf { int x; };
struct ifnet { int if_flags; void *if_softc; };
struct espwifi_softc { struct { struct ifnet ec_if; } sc_ec; bool sc_attached;
 uint8_t sc_mac[6]; void *sc_ipq; int sc_scan_lock; uint64_t sc_join_active;
 bool sc_joined,sc_join_stopped,sc_link,sc_radio_ready,sc_ptk_installed;
 bool sc_join_sae;
 bool sc_join_pending,sc_join_disconnect_pending,sc_join_rescan_pending;
 unsigned sc_join_eapol_boundary_seen;bool sc_join_eapol_seen;
 uint8_t sc_key_slots,sc_group_key_slots,sc_igtk_slots;
 uint64_t sc_key_generation,sc_join_generation;
 void *sc_scan_ctl_sem;unsigned sc_port_authorized; };
static struct espwifi_softc espwifi_sc; static struct mbuf mb;
static unsigned char copied[1514];static int copied_len,fail,queued,wiped;
static struct mbuf *m_devget(void *p,int n,int o,struct ifnet *i) {
 (void)o;(void)i;if(fail)return NULL;copied_len=n;memcpy(copied,p,n);return &mb; }
static void explicit_memset(void *p,int v,size_t n) { memset(p,v,n);wiped++; }
static int splnet(void) { return 0; }static void splx(int s) { (void)s; }
static void if_percpuq_enqueue(void *q,struct mbuf *m) { (void)q;assert(m==&mb);queued++; }
static int locked;
static void mutex_spin_enter(int *p) { (void)p;assert(!locked);locked=1; }
static void mutex_spin_exit(int *p) { (void)p;assert(locked);locked=0; }
static unsigned atomic_load_acquire(unsigned *p) { return *p; }
static void atomic_store_release(unsigned *p,unsigned v) { *p=v; }
static unsigned signals,leaves,sae_cancels;
static unsigned atomic_cas_uint(unsigned *p,unsigned old,unsigned value) {
 unsigned seen=*p;if(seen==old)*p=value;return seen; }
static void espwifi_os_sem_give(void *p) { (void)p;signals++; }
static const char *last_log;static unsigned log_calls;
static void espwifi_os_log(const char *fmt,...) { last_log=fmt;log_calls++; }
static void espwifi_if_sae_cancel(struct espwifi_softc *sc) { (void)sc;sae_cancels++; }
static unsigned scan_aborts,tx_invalidates;
static void espwifi_if_sta_scan_abort(struct espwifi_softc *sc) { (void)sc;scan_aborts++; }
static void espwifi_if_action_tx_invalidate(struct espwifi_softc *sc) { (void)sc;tx_invalidates++; }
static void if_link_state_change(struct ifnet *p,int s) { (void)p;(void)s;leaves++; }
#define LINK_STATE_DOWN 0
''' + closed_generation.group() + closed.group() + f.group() + r'''
int main(void) {
 const uint8_t src[6]={1,2,3,4,5,6}, msg[4]={2,3,0,0};
 assert(espwifi_if_rx_eapol(src,msg,4)==-1 && !queued);
 assert(last_log!=NULL && strstr(last_log,"EAPOL reject stage=boundary")!=NULL);
 assert(log_calls==1);
 espwifi_sc.sc_attached=true;
	/* Simulate the per-join reset before exercising a second boundary. */
	espwifi_sc.sc_join_eapol_boundary_seen=0;
 assert(espwifi_if_rx_eapol(src,msg,4)==-1 && !queued);
 assert(last_log!=NULL && strstr(last_log,"EAPOL reject stage=boundary")!=NULL);
	assert(log_calls==2);
 espwifi_sc.sc_ec.ec_if.if_flags=IFF_RUNNING;
 espwifi_sc.sc_ec.ec_if.if_softc=&espwifi_sc;
 memset(espwifi_sc.sc_mac,0xaa,6);
 espwifi_sc.sc_join_active=1;
 assert(espwifi_if_rx_eapol(src,msg,4)==1 && !queued);
 espwifi_sc.sc_joined=true;
 assert(espwifi_if_rx_eapol(NULL,msg,4)==-1);
 assert(espwifi_if_rx_eapol(src,NULL,4)==-1);
 assert(espwifi_if_rx_eapol(src,msg,0)==-1);
 assert(espwifi_if_rx_eapol(src,msg,1501)==-1);
 uint8_t eap[8]={2,0,0,4,1,1,0,4};
 uint8_t start[4]={2,1,0,0},logoff[4]={2,2,0,0};
 uint8_t truncated[4]={2,3,0,1};
 assert(espwifi_if_rx_eapol(src,eap,sizeof(eap))==1 && queued==1);
 assert(copied_len==ETHER_HDR_LEN+sizeof(eap) && copied[13]==0x8e &&
     copied[15]==0 && !memcmp(copied+ETHER_HDR_LEN,eap,sizeof(eap)));
 assert(espwifi_if_rx_eapol(src,start,sizeof(start))==1 && queued==2);
 assert(copied_len==ETHER_HDR_LEN+sizeof(start) && copied[15]==1 &&
     !memcmp(copied+ETHER_HDR_LEN,start,sizeof(start)));
 assert(espwifi_if_rx_eapol(src,logoff,sizeof(logoff))==1 && queued==3);
 assert(copied_len==ETHER_HDR_LEN+sizeof(logoff) && copied[15]==2 &&
     !memcmp(copied+ETHER_HDR_LEN,logoff,sizeof(logoff)));
 espwifi_sc.sc_radio_ready=true;espwifi_sc.sc_link=true;
 espwifi_sc.sc_port_authorized=1;
 assert(espwifi_if_rx_eapol(src,truncated,4)==-1 && queued==3);
 assert(!espwifi_sc.sc_port_authorized && !espwifi_sc.sc_link &&
  espwifi_sc.sc_join_disconnect_pending);
 assert(espwifi_sc.sc_join_generation==1 && espwifi_sc.sc_join_active==0 &&
  !espwifi_sc.sc_joined && !espwifi_sc.sc_ptk_installed &&
  espwifi_sc.sc_key_slots==0 && espwifi_sc.sc_group_key_slots==0 &&
  espwifi_sc.sc_igtk_slots==0 && espwifi_sc.sc_key_generation==0 &&
  espwifi_sc.sc_join_rescan_pending && signals==1 && leaves==1 &&
  sae_cancels==1 && scan_aborts==1 && tx_invalidates==1);
 espwifi_sc.sc_join_active=2;espwifi_sc.sc_joined=true;
 espwifi_sc.sc_link=true;espwifi_sc.sc_port_authorized=1;
 fail=1;assert(espwifi_if_rx_eapol(src,msg,4)==-1);
 assert(wiped==4 && queued==3);
 assert(!espwifi_sc.sc_port_authorized && !espwifi_sc.sc_link &&
  espwifi_sc.sc_join_generation==2 && espwifi_sc.sc_join_active==0 &&
  signals==2 && leaves==2 && sae_cancels==2);
 espwifi_sc.sc_join_active=3;espwifi_sc.sc_joined=true;
 fail=0;assert(espwifi_if_rx_eapol(src,msg,4)==1);
 assert(queued==4 && wiped==5 && copied_len==18 && copied[0]==0xaa);
 assert(!memcmp(copied+6,src,6) && copied[12]==0x88 && copied[13]==0x8e);
 assert(!memcmp(copied+14,msg,4));return 0;
}
'''
with tempfile.TemporaryDirectory() as td:
 c=Path(td)/'eapol.c';out=Path(td)/'eapol';c.write_text(code)
 flags=[a.cc,'-Werror','-fsanitize=address,undefined',
        '-fno-sanitize-recover=all']
 if a.analyze:
  subprocess.run(flags+['--analyze',str(c),'-o',str(Path(td)/'eapol.plist')],
      check=True)
 subprocess.run(flags+[str(c),'-o',str(out)],check=True)
 subprocess.run([str(out)],check=True)
print('actual EAPOL Ethernet ingress bounds and failure paths passed')
