# lacd bench

`bench.sh` runs lacd, built for the host, against two xl2tpd LNSes on localhost, PPPoE clients (pppd) in network namespaces on a bridge, and FreeRADIUS. It sets all of that up itself and passes or fails on the address each client gets (LNS a hands out 10.88.x, LNS b 10.89.x).

```
sudo ./bench.sh                  # all of it, about 12 minutes
sudo ./bench.sh steer radius     # without the robustness run, about 3 minutes
sudo KEEP=1 ./bench.sh steer     # keep the logs in /tmp/lacd-bench.*
```

- `steer`: domain steering with CHAP, PAP-only and MS-CHAP-only clients; `default reject` and `default a`.
- `radius`: RADIUS steering. User mode: RFC 2868 tunnel attributes, Cisco `vpdn` pairs, accept without a tunnel, wrong password, unknown user. Domain mode: the realm is looked up.
- `robust`: transparent mode with 10 clients: a burst, 5 % and 30 % loss each way, the LNS restarting, the LNS hanging.

Needs root, kernel 5.13 or later with `pppoe` and `l2tp_ppp`, pppd with `pppoe.so`, xl2tpd, freeradius, iptables and gcc. It replaces `/etc/ppp/chap-secrets`, `/etc/ppp/pap-secrets` and FreeRADIUS's users file while it runs and restores them afterwards, so run it on a VM, or let CI run it ([.github/workflows/lacd-bench.yml](../../../../../.github/workflows/lacd-bench.yml)). Stop the xl2tpd service first.
