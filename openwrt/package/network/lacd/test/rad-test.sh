#!/bin/bash
# lacd RADIUS steering bench.  LNS a = xl2tpd :1701 (10.88), LNS b = xl2tpd-b :1702 (10.89)
# MODE=user: users dave (RFC 2868 -> b), erin (Cisco vpdn -> a), frank (accept, no
# tunnel -> default a), mallory (reject).  MODE=domain: realm lookup with "cisco".
cd /root/lacd2
for p in $(pgrep -x lacd); do kill $p; done
for p in $(pgrep -x pppd); do tr "\0" " " < /proc/$p/cmdline | grep -q "plugin pppoe" && kill $p; done; sleep 1
[ -f /run/xl2tpd-b.pid ] && kill -0 $(cat /run/xl2tpd-b.pid) 2>/dev/null || xl2tpd -c /etc/xl2tpd-b/xl2tpd.conf -p /run/xl2tpd-b.pid -C /run/xl2tpd-b.control
sec=$(awk "!/^#/ && NF { print \$3; exit }" /etc/xl2tpd/l2tp-secrets)
ip link show brlac >/dev/null 2>&1 || { ip link add brlac type bridge; ip link set brlac up; }
U=(x dave@x.example erin@x.example frank@x.example mallory@x.example rita@r.example)
P=(x pw-d pw-e pw-f wrong pw-r)
for i in 1 2 3 4 5; do
  ip netns del t$i 2>/dev/null; ip link del tl$i 2>/dev/null
  ip netns add t$i; ip link add tl$i type veth peer name ts$i; ip link set ts$i netns t$i
  ip -n t$i link set ts$i up; ip link set tl$i master brlac up
done
cat > lacd.conf <<C
interface brlac
hostname steer-lac
lns a 127.0.0.1 1701
secret a $sec
lns b 127.0.0.1 1702
secret b $sec
default a
radius_server 127.0.0.1 1812
radius_secret testing123
radius_mode ${MODE:-user}
C
./lacd -c lacd.conf -f -d > lacd.log 2>&1 & sleep 1
for i in 1 2 3 4 5; do
  ip netns exec t$i pppd plugin pppoe.so ts$i user ${U[$i]} password ${P[$i]} noauth nodetach \
    nodefaultroute noipdefault maxfail 1 logfile /tmp/rt$i.log > /dev/null 2>&1 &
done
sleep ${WAIT:-30}
for i in 1 2 3 4 5; do echo "t$i ${U[$i]}: $(ip -n t$i -4 -br addr | awk "/^ppp/ {print \$3}")"; done
echo "--- lacd"; grep -E "RADIUS|LNS|rejected|tunnel up|configured|lacd on" lacd.log | head -20
echo "--- status"; grep -E "^tunnel" /var/run/lacd.status
