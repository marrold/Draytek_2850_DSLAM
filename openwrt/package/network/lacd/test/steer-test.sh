#!/bin/bash
# lacd steering bench: LNS a = xl2tpd :1701 (10.88/16), LNS b = xl2tpd-b :1702 (10.89/16)
cd /root/lacd2
pkill -x lacd; for p in $(pgrep -x pppd); do tr "\0" " " < /proc/$p/cmdline | grep -q "plugin pppoe" && kill $p; done; sleep 1
pgrep -f "xl2tpd -c /etc/xl2tpd-b" >/dev/null || xl2tpd -c /etc/xl2tpd-b/xl2tpd.conf -p /run/xl2tpd-b.pid -C /run/xl2tpd-b.control
systemctl is-active -q xl2tpd || systemctl start xl2tpd
sec=$(awk "!/^#/ && NF { print \$3; exit }" /etc/xl2tpd/l2tp-secrets)
ip link show brlac >/dev/null 2>&1 || { ip link add brlac type bridge; ip link set brlac up; }
for i in 1 2 3; do
  ip netns del t$i 2>/dev/null; ip link del tl$i 2>/dev/null
  ip netns add t$i; ip link add tl$i type veth peer name ts$i; ip link set ts$i netns t$i
  ip -n t$i link set ts$i up; ip link set tl$i master brlac up
done
cat > lacd.conf <<C
interface brlac
hostname steer-lac
auth ${AUTH:-chap}
lns a 127.0.0.1 1701
secret a $sec
lns b 127.0.0.1 1702
secret b $sec
domain a a.example
domain b b.example
default ${DEFAULT:-reject}
C
./lacd -c lacd.conf -f -d > lacd.log 2>&1 & sleep 1
U=(x alice@a.example bob@b.example carol@c.example); P=(x pw-a pw-b pw-c)
for i in 1 2 3; do
  ip netns exec t$i pppd plugin pppoe.so ts$i user ${U[$i]} password ${P[$i]} noauth nodetach \
    nodefaultroute noipdefault ${PAPONLY:+refuse-chap refuse-mschap refuse-mschap-v2} maxfail 1 logfile /tmp/st$i.log > /dev/null 2>&1 &
done
sleep ${WAIT:-25}
for i in 1 2 3; do echo "t$i ${U[$i]}: $(ip -n t$i -4 -br addr | awk "/^ppp/ {print \$3}")"; done
echo "--- lacd"; grep -E "user|LNS|up:|rejected|tunnel up|steering|transparent" lacd.log | head -20
echo "--- status"; cat /var/run/lacd.status
