#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# lacd robustness bench (run as root on a Linux host with xl2tpd as LNS on
# 127.0.0.1, bridge 'brlac' for the subscriber side, pppd + pppoe.so):
# secret file, 10-session burst, 30% loss, LNS restart, LNS hang.
N=${N:-10}
LACD=${LACD:-./lacd}
lns_restart() {
  systemctl stop xl2tpd; pkill -x xl2tpd; sleep 1; rm -f /run/xl2tpd.pid /var/run/xl2tpd/l2tp-control
  systemctl start xl2tpd
  for t in 1 2 3 4 5; do ss -uln | grep -q ':1701 ' && return 0; sleep 1; done
  echo "LNS did not start"; exit 1
}
pkill -x lacd; pkill -x pppd; sleep 1
lns_restart
ip link show brlac >/dev/null 2>&1 || { ip link add brlac type bridge; ip link set brlac up; }
for i in $(seq 1 $N); do
  ip netns del s$i 2>/dev/null; ip link del vl$i 2>/dev/null
  ip netns add s$i; ip link add vl$i type veth peer name vs$i; ip link set vs$i netns s$i
  ip -n s$i link set vs$i up; ip link set vl$i master brlac up
done
count() { local c=0; for i in $(seq 1 $N); do ip -n s$i -4 -br addr | grep -q '^ppp.*10\.88\.' && c=$((c+1)); done; echo "    $c/$N sessions up"; }
clients() { for i in $(seq 1 $N); do ip netns exec s$i pppd plugin pppoe.so vs$i user lactest password lacpass noauth nodetach nodefaultroute noipdefault persist holdoff 3 maxfail 0 logfile /tmp/rb-ppp$i.log >/dev/null 2>&1 & done; }
lns_pppd() { for p in $(pgrep -x pppd); do tr '\0' ' ' < /proc/$p/cmdline | grep -q options.xl2tpd && echo $p; done; }
loss() { iptables -$1 INPUT -i lo -p udp --dport 1701 -m statistic --mode random --probability $2 -j DROP
         iptables -$1 INPUT -i lo -p udp --sport 1701 -m statistic --mode random --probability $2 -j DROP; }
since() { tail -n +$1 /tmp/rb-lacd.log; }

printf 'labsecret\n' > /tmp/rb.secret; chmod 600 /tmp/rb.secret
$LACD -i brlac -l 127.0.0.1 -S /tmp/rb.secret -f -d > /tmp/rb-lacd.log 2>&1 & LP=$!
sleep 1
echo "=== A: lacd argv (secret must not appear)"; echo -n "    "; tr '\0' ' ' < /proc/$LP/cmdline; echo
echo "=== B: burst of $N clients"; clients; sleep 20; count
echo "    queue-full warnings: $(grep -c 'queue full' /tmp/rb-lacd.log)"
for P in 0.05 0.3; do
echo "=== C: $P loss each way (control + data); LNS sessions killed, clients redial"
loss I $P; kill $(lns_pppd) 2>/dev/null; sleep 60; count
echo "    retransmits so far: $(grep -c retransmit /tmp/rb-lacd.log)"; loss D $P
echo "    loss removed:"; sleep 30; count
done
echo "=== D: LNS restart"; M=$(wc -l < /tmp/rb-lacd.log)
lns_restart; sleep 40; count
since $M | grep -E 'tunnel (up|down)|StopCCN' | head -5 | sed 's/^/    /'
echo "=== E: LNS hangs (SIGSTOP xl2tpd)"; M=$(wc -l < /tmp/rb-lacd.log)
XP=$(pgrep -x xl2tpd); kill -STOP $XP; T0=$(date +%s)
for t in $(seq 1 200); do sleep 1; since $M | grep -q 'tunnel down' && break; done
echo "    tunnel declared down after $(( $(date +%s) - T0 )) s"; count
kill -CONT $XP; sleep 45; count
since $M | grep -E 'tunnel (up|down)|SCCRQ' | head -6 | sed 's/^/    /'
echo "=== warnings/errors in lacd log"
grep -viE 'l2tp (tx|rx)|retransmit' /tmp/rb-lacd.log | grep -iE 'warn|err|fail|full|timed' | sed 's/^[^a-z]*//' | sort | uniq -c | head
kill $LP; pkill -x pppd; true
