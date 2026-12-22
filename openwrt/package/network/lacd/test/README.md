# lacd test benches

Run as root on a Linux host (kernel >= 5.13, `pppd` with `pppoe.so`, `xl2tpd`;
`freeradius` for the RADIUS bench).  Subscribers are pppd PPPoE clients in
network namespaces on a bridge `brlac`; the LNSes are xl2tpd + pppd on
localhost.  Build lacd for the host first (`gcc -O2 -o lacd lacd.c md5.c`).

* `lacrobust.sh` — transparent mode, one LNS: 10-session burst, 5 % and 30 %
  loss each way, LNS restart, LNS hang.
* `steer-test.sh` — domain steering: LNS a = xl2tpd on :1701, LNS b = a second
  xl2tpd (`-c /etc/xl2tpd-b/xl2tpd.conf`, `port = 1702`, its own `ip range`);
  users alice@a.example → a, bob@b.example → b, carol@c.example → rejected
  (`DEFAULT=a`: → a; `PAPONLY=1`: PAP-only clients; `AUTH=pap|chap|...`).
* `rad-test.sh` — RADIUS steering (`MODE=user|domain`) against FreeRADIUS on
  localhost (`testing123`), with users such as
  ```
  dave@x.example Cleartext-Password := "pw-d"
  	Tunnel-Type:1 = L2TP, Tunnel-Medium-Type:1 = IP,
  	Tunnel-Server-Endpoint:1 = "127.0.0.1:1702", Tunnel-Password:1 = "<l2tp secret>"
  erin@x.example Cleartext-Password := "pw-e"
  	Cisco-AVPair = "vpdn:tunnel-type=l2tp", Cisco-AVPair += "vpdn:ip-addresses=127.0.0.1",
  	Cisco-AVPair += "vpdn:l2tp-tunnel-password=<l2tp secret>"
  r.example Cleartext-Password := "cisco"
  	Tunnel-Type:1 = L2TP, Tunnel-Medium-Type:1 = IP,
  	Tunnel-Server-Endpoint:1 = "127.0.0.1:1702", Tunnel-Password:1 = "<l2tp secret>"
  ```
  (and the same users in the LNSes' chap-secrets / pap-secrets).

The scripts read the L2TP tunnel secret from `/etc/xl2tpd/l2tp-secrets`.
