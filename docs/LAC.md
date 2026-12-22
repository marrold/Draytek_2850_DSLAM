# lacd — PPPoE → L2TPv2 LAC for the Vigor 2850 (OpenWrt)

Goal: subscribers bring up PPPoE towards the Vigor (VDSL side); instead of
terminating PPP, the Vigor tunnels each session to an upstream LNS over L2TPv2
(RFC 2661).  The LNS authenticates and addresses the user.

## Architecture

Userspace handles control only; the kernel forwards PPP frames between the
PPPoE channel and the L2TP channel (`PPPIOCBRIDGECHAN`, Linux ≥ 5.13).

```
PPPoE client ──eth0.<vid>──[AF_PPPOX/PX_PROTO_OE sock]→ ppp chan A ┐
                                                                    ├ PPPIOCBRIDGECHAN
LNS ──UDP 1701──[tunnel UDP sock]+[AF_PPPOX/PX_PROTO_OL2TP sock]→ ppp chan B ┘
```

Per session: PPPoE socket → `PPPIOCGCHAN` → open /dev/ppp, `PPPIOCATTCHAN` (fd A);
PPPoL2TP socket (connect with tunnel fd + local/peer tunnel & session ids) →
`PPPIOCGCHAN` → /dev/ppp `PPPIOCATTCHAN` (fd B); `ioctl(A, PPPIOCBRIDGECHAN, &chanB)`
(and B → A).  Teardown: `PPPIOCUNBRIDGECHAN`, close.

Kernel tunnel: the L2TP UDP socket (connected to the LNS) is attached by
opening a PPPoL2TP socket with session ids 0/0 ("tunnel management socket");
control messages are sent/received on the UDP socket by lacd (the kernel
passes packets with the T bit (control) up to the UDP socket).

## Phases

1. **Transparent LAC** (now): one configured LNS for every session; no local
   LCP/auth — bridge right after PADS, the LNS negotiates LCP and CHAP/PAP with
   the client end to end.
2. **Steering** (later): local LCP + CHAP challenge to learn the username;
   choose LNS by realm or RADIUS (Tunnel-Type/Medium/Server-Endpoint/
   Password); send Proxy LCP / Proxy Authen AVPs in ICCN.

## L2TPv2 control (phase 1 subset)

* Tunnel: SCCRQ → SCCRP → SCCCN; HELLO every 60 s; StopCCN on shutdown.
  AVPs: Message Type, Protocol Version (1.0), Host Name, Framing Caps (sync),
  Assigned Tunnel ID, Receive Window Size; optional Challenge/Challenge
  Response (MD5(type || secret || challenge)) when a secret is configured.
* Session (incoming call): ICRQ (Assigned Session ID, Call Serial Number,
  Bearer Type, Calling Number = client MAC) → ICRP → ICCN (TX Connect Speed,
  Framing Type = sync); CDN with Result Code to clear.
* Reliable delivery: Ns/Nr; 64-entry tx queue sent within the peer's Receive
  Window Size (from SCCRP, default 4); retransmit 1,2,4,8,8,8 s then tunnel
  down (~31 s); out-of-sequence rx held (16 slots) and processed in order;
  ZLB Ns = next Ns the peer will actually see (not the next one allocated).

## PPPoE discovery

Raw `AF_PACKET`/ETH_P_PPP_DISC on the subscriber interface: PADI → PADO
(AC-Name, Service-Name echo, AC-Cookie = HMAC of client MAC), PADR → check
cookie, allocate session id, start L2TP session, PADS once the call is up
(or PADS immediately and bridge when ICRP arrives — decide by testing);
PADT both ways for teardown (L2TP CDN ↔ PADT).

## Config (UCI, /etc/config/lacd)

```
config lacd 'main'
	option enabled '0'
	option interface 'vdsl'          # logical iface facing subscribers
	option hostname 'vigor2850-lac'
	option ac_name 'vigor2850'
	option max_sessions '64'

config lns 'default'
	option address '203.0.113.10'
	option port '1701'
	option secret ''                 # tunnel auth (optional)
```
Since the config split (2026-12-21) lacd is a plain service: enable it and put
switch port 5 in VLAN 10 (interface `vdsl`) so PPPoE from the VDSL side reaches
the CPU.  It refuses to start if the PPPoE server (/etc/config/pppoe) is
enabled on the same interface.  LuCI: luci-app-lacd.

## Test bench

LNS = xl2tpd + pppd on a Linux host; subscriber = a PPPoE client behind the
VDSL line; success = the client gets an address from the LNS pool and the
LNS's pppd logs the user's CHAP.  Scripted benches (netns clients, xl2tpd
LNSes, FreeRADIUS) in `openwrt/package/network/lacd/test/bench.sh`: it sets
all of that up itself and passes or fails on the address each client gets.
CI runs it on pull requests that touch lacd and before each release
(`.github/workflows/lacd-bench.yml`).

## Status (2026-12-20/21)

`openwrt/package/network/lacd/` (lacd.c + md5.c, ~800 lines; 8.7 KB ipk for
mips_24kc).  Tested on a netns bench on a Linux host (x86 build, kernel 6.1;
PPPoE client = pppd in netns, LNS = xl2tpd + pppd on the same host):
* PADI/PADO/PADR → SCCRQ/SCCRP/SCCCN → ICRQ/ICRP/ICCN → PPPIOCBRIDGECHAN →
  PADS; client and LNS ran LCP + CHAP end to end; client got 10.88.0.10 from
  the LNS pool; ping through the bridged channels OK.
* Tunnel authentication with a shared secret (xl2tpd `challenge = yes`): OK.
* Two concurrent sessions in one tunnel: OK (10.88.0.10 / .11).
* Teardown: client hangs up → LCP TermReq to LNS → CDN → session freed; LNS
  kills the session → CDN → PADT → client "LCP terminated by peer": OK.
* On the Vigor (2026-12-21): PPPoE client behind the VDSL line → lacd →
  RouterOS LNS on a test rig (0% loss, ~10 ms; RouterOS
  accepts calls without proxy LCP).  At the time it was wired
  in as vdsl role `lac` via vdsl-setup; that was replaced by /etc/config/lacd
  in the config split.
* Loss/restart recovery and >2 sessions: see Robustness below.  Still not
  tested: HELLO keepalive over long idle periods.

## Robustness (2026-12-21)

Bench `openwrt/package/network/lacd/test/bench.sh robust` (netns clients,
xl2tpd LNS on lo, iptables random drop on UDP 1701).  Bugs found and fixed:
* tx queue was 8 fixed slots, no window: messages beyond 8 unacked were sent
  once and never retransmitted → ring queue + peer window.
* no rx reordering: under loss xl2tpd's retransmit bursts arrive out of order
  and only the exact next Ns was accepted → wedged receive side (and the
  LNS's StopCCN discarded too) → hold out-of-sequence messages.
* ZLB carried the next *allocated* Ns while messages were still queued behind
  the window; xl2tpd drops such ZLBs as out of order, so it never saw our
  acks → ZLB Ns = first unsent.
* abandoned calls (setup timeout, late ICRP) left orphan sessions at the LNS
  → send CDN.
* secret on argv → `lacd -S file`; init writes /var/run/lacd.secret (0600).

Result (10 clients): burst 10/10; 5% loss each way 10/10; 30% loss each way
(control + data) slow, all 10/10 within 30 s of loss clearing; LNS restart
(StopCCN) 10/10; LNS hung → tunnel declared down (~30-60 s), 10/10 after it
returns.  Deployed to the Vigor 2026-12-21.

* TODO: LNS failover / multiple LNS; phase 2 steering; interop with
  accel-ppp (RouterOS works).

## Steering by domain (2026-12-21, phase 1: implemented)

Modes (`lacd.main.auth`): **transparent** (as before: call set up at PADR, the
LNS does LCP + auth) or **steering** (automatic when there is more than one
LNS, any domain, or `default reject`; or forced with chap / chap-only / pap).

Steering, per session:
1. PADR → PADS straight away, PPPoE session socket + PPP channel.
2. lacd runs LCP itself on the channel: MRU ≤ 1492, magic, auth CHAP-MD5
   (PAP if the client refuses CHAP-MD5 or proposes MS-CHAP; `chap-only`
   refuses instead); rejects PFC/ACFC/multilink/callback/auth-us.
3. CHAP challenge (or wait for PAP) → user name.
4. LNS = the `lns` section listing the realm after the last `@`
   (case-insensitive), else `default` (or reject: CHAP Failure / PAP Nak, LCP
   Terminate, PADT).
5. Tunnel to that LNS (one control connection per LNS, opened on demand),
   ICRQ/ICRP, ICCN with the RFC 2661 proxy AVPs: 26/27/28 initial received /
   last sent / last received LCP CONFREQ, 29 proxy authen type (2 CHAP, 3 PAP),
   30 name, 31 challenge, 32 id, 33 response (or PAP password).  **Not
   mandatory** (M bit clear): xl2tpd closes the call on an unknown mandatory
   AVP 26.
6. Bridge the channels in the kernel as in transparent mode.  An LNS that
   ignores proxying renegotiates LCP and authenticates again (xl2tpd/pppd:
   tested; the client copes).

Config (`/etc/config/lacd` → `/var/run/lacd.conf`, mode 600):
```
config lacd 'main'
	option auth 'auto'            # auto | chap | chap-only | pap | transparent
	option default 'default'      # lns section for unmatched users, or 'reject'
config lns 'isp_a'
	option address '192.0.2.10'
	option secret '...'
	list domain 'isp-a.example'
```
Status: `tunnel NAME ADDR:PORT STATE SINCE LTID PTID` per LNS, `session ...
<lns> <user>`.

`lacd -t -i IFACE -c FILE` checks a configuration and prints the mode it
would run in (the init script runs it before starting lacd, and logs why it
won't start).  An unknown `auth` or `radius_mode` value is an error, not a
fallback to transparent / user mode (2026-12-22).

Bench (`test/bench.sh steer`): xl2tpd LNS a :1701 (10.88/16) and
LNS b :1702 (10.89/16), pppd PPPoE clients in netns.  alice@a.example →
10.88.0.10, bob@b.example → 10.89.0.10, carol@c.example rejected (or → a with
`default a`); CHAP clients, refuse-chap (MS-CHAPv2) and PAP-only clients.

## Steering by RADIUS (2026-12-22, phase 2: implemented)

With `radius_server` set, RADIUS is asked first, after local LCP + auth.

Access-Request:
* `radius_mode user`: User-Name = the subscriber, CHAP-Password +
  CHAP-Challenge (CHAP) or User-Password (PAP).  Access-Reject = the user is
  refused (CHAP Failure, LCP Terminate, PADT).
* `radius_mode domain` (Cisco-style VPDN lookup): User-Name = the realm,
  User-Password = `radius_password` (default `cisco`), Service-Type Outbound.
  Access-Reject = no VPDN for the realm → domains / default.
* Always: NAS-Identifier (`radius_nas_id`, default the L2TP host name),
  NAS-IP-Address (our source address), NAS-Port (PPPoE session id),
  NAS-Port-Type Ethernet, Calling-Station-Id (client MAC),
  Message-Authenticator.  3 tries, 3 s apart; no answer → domains / default.
  The reply's Response Authenticator is checked.

Access-Accept, first match wins:
1. RFC 2868 tunnel attributes, grouped by tag, lowest Tunnel-Preference first:
   Tunnel-Type L2TP (or absent), Tunnel-Medium-Type IPv4 (or absent),
   Tunnel-Server-Endpoint (IPv4; `a.b.c.d:port` accepted too, for tests),
   Tunnel-Password (salt-decrypted), Tunnel-Client-Auth-Id (our host name in
   SCCRQ for that tunnel).
2. Cisco `cisco-avpair` (vendor 9, type 1): `vpdn:tunnel-type=l2tp`,
   `vpdn:ip-addresses=` (first address of the first `/` group),
   `vpdn:l2tp-tunnel-password=`.
3. Neither: domains / default.

The LNS: a configured `lns` with the same address, port and secret is reused;
otherwise a tunnel `r-<address>` is created for it and closed after 5 minutes
without sessions (up to 16 tunnels in all).

Not yet: failover to the next endpoint / priority group; hostnames as
endpoints; RADIUS accounting from the LAC; several RADIUS servers.

Tests:
* Bench (FreeRADIUS 3.2.1, `test/bench.sh radius`): per user — dave
  (RFC 2868, endpoint :1702) → LNS b, erin (Cisco vpdn) → LNS a, frank
  (accept, no tunnel) → default a, mallory (wrong password) and rita (not in
  RADIUS) refused; domain lookup — rita@r.example → b, x.example (no entry) →
  default; with LNS b not configured, dave's reply created `r-127.0.0.1`.
* On the Vigor (2026-12-22): a small RADIUS server (own
  RFC 2868 encoder, port 1912), domain lookup: alice@a.example → realm
  a.example → new tunnel `r-192.0.2.10` to a remote xl2tpd LNS (tunnel auth
  with the decrypted Tunnel-Password: OK); lactest (no realm) → Reject →
  default = RouterOS LNS.  Domain steering without RADIUS on the same rig:
  lactest → RouterOS, alice@a.example → the remote xl2tpd.  (Whether RouterOS uses the proxy
  authentication or re-authenticates isn't visible in its log.)
