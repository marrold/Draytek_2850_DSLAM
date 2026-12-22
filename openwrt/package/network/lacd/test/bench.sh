#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# lacd bench: lacd built for the host, two xl2tpd LNSes on localhost, PPPoE
# clients (pppd) in network namespaces on a bridge, and FreeRADIUS.  Each
# check passes or fails on the address a client gets (LNS a hands out
# 10.88.x, LNS b 10.89.x) or on what lacd logs.  About 12 minutes.
#
#   steer      domain steering: CHAP, PAP-only and MS-CHAP-only clients,
#              default reject / default a
#   radius     RADIUS steering, user mode (RFC 2868 and Cisco attributes,
#              accept without a tunnel, reject) and domain mode
#   robust     transparent mode, 10 clients: burst, 5 % and 30 % loss, LNS
#              restart, LNS hang (the timings of the 2026-12-21 bench)
#
# usage: sudo bench.sh [steer] [radius] [robust]     (default: all three)
#
# Run it on a disposable machine (CI, a VM): it needs root, and it replaces
# /etc/ppp/chap-secrets, /etc/ppp/pap-secrets and FreeRADIUS's users file
# while it runs (restored at the end).  Needs kernel >= 5.13 with pppoe and
# l2tp_ppp, pppd with pppoe.so, xl2tpd, freeradius, iptables, gcc.  The
# xl2tpd and freeradius services must not hold ports 1701/1702 and 1812:
# stop xl2tpd's; this script restarts freeradius's with its users.

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../src
D=$(mktemp -d /tmp/lacd-bench.XXXXXX)
chmod 755 "$D"
SECRET=labsecret
LACD=$D/lacd
LACD_PID=
fails=0
ok() { echo "ok: $*"; }
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }
say() { echo "=== $*"; }

[ "$(id -u)" = 0 ] || { echo "bench.sh: run as root"; exit 1; }

# --- set-up -----------------------------------------------------------------

RADUSERS=
for f in /etc/freeradius/3.0/mods-config/files/authorize /etc/raddb/mods-config/files/authorize; do
	[ -f "$f" ] && RADUSERS=$f && break
done

backup() { [ -e "$1" ] && cp -a "$1" "$D/backup.$(basename "$1")"; }
restore() { [ -e "$D/backup.$(basename "$1")" ] && cp -a "$D/backup.$(basename "$1")" "$1"; }

cleanup() {
	stop_clients
	stop_lacd
	for n in a b; do [ -f "$D/xl2tpd-$n.pid" ] && kill "$(cat "$D/xl2tpd-$n.pid")" 2>/dev/null; done
	pkill -f "file $D/options.lns" 2>/dev/null
	iptables -D INPUT -i lo -p udp --dport 1701 -m statistic --mode random --probability 0.05 -j DROP 2>/dev/null
	iptables -D INPUT -i lo -p udp --dport 1701 -m statistic --mode random --probability 0.3 -j DROP 2>/dev/null
	iptables -D INPUT -i lo -p udp --sport 1701 -m statistic --mode random --probability 0.05 -j DROP 2>/dev/null
	iptables -D INPUT -i lo -p udp --sport 1701 -m statistic --mode random --probability 0.3 -j DROP 2>/dev/null
	for ns in $(ip netns list | awk '/^lb[0-9]/ {print $1}'); do ip netns del "$ns"; done
	ip link del brlac 2>/dev/null
	restore /etc/ppp/chap-secrets; restore /etc/ppp/pap-secrets
	if [ -n "$RADUSERS" ]; then restore "$RADUSERS"; systemctl restart freeradius 2>/dev/null; fi
	[ -n "${KEEP:-}" ] || rm -rf "$D"
}
trap cleanup EXIT

modprobe pppoe 2>/dev/null; modprobe l2tp_ppp 2>/dev/null
for m in pppoe l2tp_ppp; do
	[ -d /sys/module/$m ] || { echo "bench.sh: kernel module $m missing"; exit 1; }
done
for c in pppd xl2tpd iptables gcc; do
	command -v $c >/dev/null || { echo "bench.sh: $c missing"; exit 1; }
done

gcc -O2 -Wall -o "$LACD" "$SRC/lacd.c" "$SRC/md5.c" || { echo "bench.sh: lacd build failed"; exit 1; }

# users: on both LNSes (the LNS's pppd authenticates them again) and in RADIUS
USERS="lactest:lacpass alice@a.example:pw-a bob@b.example:pw-b carol@c.example:pw-c
dave@x.example:pw-d erin@x.example:pw-e frank@x.example:pw-f rita@r.example:pw-r"
backup /etc/ppp/chap-secrets; backup /etc/ppp/pap-secrets
mkdir -p /etc/ppp
: > /etc/ppp/chap-secrets
for u in $USERS; do printf '"%s" * "%s" *\n' "${u%%:*}" "${u#*:}" >> /etc/ppp/chap-secrets; done
cp /etc/ppp/chap-secrets /etc/ppp/pap-secrets
chmod 600 /etc/ppp/chap-secrets /etc/ppp/pap-secrets

printf '* * %s\n' "$SECRET" > "$D/l2tp-secrets"
chmod 600 "$D/l2tp-secrets"
for n in a b; do
	if [ $n = a ]; then port=1701 net=10.88; else port=1702 net=10.89; fi
	cat > "$D/xl2tpd-$n.conf" <<EOF
[global]
listen-addr = 127.0.0.1
port = $port
auth file = $D/l2tp-secrets
access control = no

[lns default]
ip range = $net.0.10-$net.0.250
local ip = $net.0.1
require authentication = yes
challenge = yes
name = lns-$n
pppoptfile = $D/options.lns-$n
length bit = yes
EOF
	cat > "$D/options.lns-$n" <<EOF
name lns-$n
noccp
nodefaultroute
noproxyarp
mtu 1410
mru 1410
lcp-echo-interval 10
lcp-echo-failure 3
EOF
done

lns_start() {	# a|b
	xl2tpd -D -c "$D/xl2tpd-$1.conf" -p "$D/xl2tpd-$1.run.pid" -C "$D/xl2tpd-$1.control" \
		>> "$D/xl2tpd-$1.log" 2>&1 &
	echo $! > "$D/xl2tpd-$1.pid"
	local port=1701; [ "$1" = b ] && port=1702
	for _ in $(seq 1 10); do ss -uln | grep -q "127.0.0.1:$port " && return 0; sleep 1; done
	echo "bench.sh: LNS $1 did not start"; cat "$D/xl2tpd-$1.log"; exit 1
}
lns_stop() {
	[ -f "$D/xl2tpd-$1.pid" ] && kill "$(cat "$D/xl2tpd-$1.pid")" 2>/dev/null
	for _ in $(seq 1 10); do [ -f "$D/xl2tpd-$1.pid" ] && kill -0 "$(cat "$D/xl2tpd-$1.pid")" 2>/dev/null || break; sleep 1; done
	rm -f "$D/xl2tpd-$1.pid" "$D/xl2tpd-$1.run.pid" "$D/xl2tpd-$1.control"
}
lns_pppd() { pgrep -f "file $D/options.lns-$1"; }

ip link add brlac type bridge 2>/dev/null; ip link set brlac up

# client namespaces lb1..lbN, each with a veth on brlac
netns() {	# N
	local i
	for i in $(seq 1 "$1"); do
		ip netns del lb$i 2>/dev/null; ip link del vl$i 2>/dev/null
		ip netns add lb$i
		ip link add vl$i type veth peer name vs$i
		ip link set vs$i netns lb$i
		ip -n lb$i link set vs$i up
		ip link set vl$i master brlac up
	done
}
client() {	# N user password [pppd options]
	local i=$1 u=$2 p=$3; shift 3
	ip netns exec lb$i pppd plugin pppoe.so vs$i user "$u" password "$p" noauth nodetach \
		nodefaultroute noipdefault "$@" logfile "$D/client$i.log" >/dev/null 2>&1 &
}
stop_clients() {
	local p
	for p in $(pgrep -x pppd); do
		tr '\0' ' ' < /proc/$p/cmdline 2>/dev/null | grep -q 'plugin pppoe' && kill "$p" 2>/dev/null
	done
	sleep 1
}
addr() { ip -n lb$1 -4 -br addr 2>/dev/null | awk '/^ppp/ {sub(/\/.*/, "", $3); print $3}'; }

start_lacd() {	# lacd arguments
	: > "$D/lacd.log"
	"$LACD" "$@" -f -d >> "$D/lacd.log" 2>&1 &
	LACD_PID=$!
	sleep 1
	kill -0 $LACD_PID 2>/dev/null || { fail "lacd did not start: $(tail -3 "$D/lacd.log")"; return 1; }
}
stop_lacd() {
	[ -n "$LACD_PID" ] && kill $LACD_PID 2>/dev/null && wait $LACD_PID 2>/dev/null
	LACD_PID=
}

# expect: "N=a" (address from LNS a), "N=b", "N=none"; waits up to WAIT
# seconds for the clients that should come up, then 5 s more for the others
expect() {	# label WAIT N=x...
	local label=$1 wait=$2 e i want got pending got_lns
	shift 2
	for _ in $(seq 1 "$wait"); do
		pending=0
		for e in "$@"; do
			i=${e%%=*} want=${e#*=}
			[ "$want" = none ] && continue
			case "$(addr "$i")" in 10.88.*) [ "$want" = a ] || pending=1 ;; 10.89.*) [ "$want" = b ] || pending=1 ;; *) pending=1 ;; esac
		done
		[ $pending = 0 ] && break
		sleep 1
	done
	sleep 5
	for e in "$@"; do
		i=${e%%=*} want=${e#*=}
		got=$(addr "$i")
		case "$got" in 10.88.*) got_lns=a ;; 10.89.*) got_lns=b ;; "") got_lns=none ;; *) got_lns="other($got)" ;; esac
		if [ "$got_lns" = "$want" ]; then
			ok "$label: client $i ${CLIENT_USER[$i]:-} -> $want${got:+ ($got)}"
		else
			fail "$label: client $i ${CLIENT_USER[$i]:-} got $got_lns, expected $want"
			sed 's/^/    client: /' "$D/client$i.log" 2>/dev/null | tail -8
		fi
	done
}
declare -a CLIENT_USER

dump_logs() {
	echo "--- lacd log (last 30 lines)"; tail -30 "$D/lacd.log" | sed 's/^/    /'
}

# --- steer: domain steering -------------------------------------------------

steer_case() {	# label auth default [client pppd options]
	# auth: as in /etc/config/lacd; 'auto' is no auth line, as the init script writes it
	local label=$1 auth=$2 def=$3; shift 3
	cat > "$D/lacd.conf" <<EOF
interface brlac
hostname steer-lac
$([ "$auth" = auto ] || echo "auth $auth")
lns a 127.0.0.1 1701
secret a $SECRET
lns b 127.0.0.1 1702
secret b $SECRET
domain a a.example
domain b b.example
default $def
EOF
	start_lacd -c "$D/lacd.conf" || return
	CLIENT_USER=(x alice@a.example bob@b.example carol@c.example)
	client 1 alice@a.example pw-a maxfail 1 "$@"
	client 2 bob@b.example pw-b maxfail 1 "$@"
	client 3 carol@c.example pw-c maxfail 1 "$@"
	local carol=none; [ "$def" = a ] && carol=a
	local before=$fails
	expect "$label" 25 1=a 2=b 3=$carol
	[ $fails = "$before" ] || dump_logs
	stop_clients; stop_lacd
}

bench_steer() {
	say "steer: domain steering (LNS a :1701, LNS b :1702)"
	netns 3
	steer_case "steer chap, default reject" chap reject
	steer_case "steer chap, default a" chap a
	steer_case "steer PAP-only clients" auto reject refuse-chap refuse-mschap refuse-mschap-v2 refuse-eap
	steer_case "steer MS-CHAP-only clients" auto reject refuse-chap refuse-eap
}

# --- radius: RADIUS steering ------------------------------------------------

bench_radius() {
	say "radius: RADIUS steering (FreeRADIUS on localhost)"
	[ -n "$RADUSERS" ] || { fail "radius: FreeRADIUS's users file not found"; return; }
	backup "$RADUSERS"
	{
		cat <<EOF
dave@x.example Cleartext-Password := "pw-d"
	Tunnel-Type:1 = L2TP, Tunnel-Medium-Type:1 = IP,
	Tunnel-Server-Endpoint:1 = "127.0.0.1:1702", Tunnel-Password:1 = "$SECRET"

erin@x.example Cleartext-Password := "pw-e"
	Cisco-AVPair = "vpdn:tunnel-type=l2tp", Cisco-AVPair += "vpdn:ip-addresses=127.0.0.1",
	Cisco-AVPair += "vpdn:l2tp-tunnel-password=$SECRET"

frank@x.example Cleartext-Password := "pw-f"

r.example Cleartext-Password := "cisco"
	Tunnel-Type:1 = L2TP, Tunnel-Medium-Type:1 = IP,
	Tunnel-Server-Endpoint:1 = "127.0.0.1:1702", Tunnel-Password:1 = "$SECRET"

EOF
		cat "$D/backup.$(basename "$RADUSERS")"
	} > "$RADUSERS"
	systemctl restart freeradius || { fail "radius: freeradius did not restart"; journalctl -u freeradius -n 20 --no-pager; return; }
	for _ in $(seq 1 10); do ss -uln | grep -q ':1812 ' && break; sleep 1; done

	netns 5
	CLIENT_USER=(x dave@x.example erin@x.example frank@x.example mallory@x.example rita@r.example)
	local mode before
	for mode in user domain; do
		cat > "$D/lacd.conf" <<EOF
interface brlac
hostname steer-lac
lns a 127.0.0.1 1701
secret a $SECRET
lns b 127.0.0.1 1702
secret b $SECRET
default a
radius_server 127.0.0.1 1812
radius_secret testing123
radius_mode $mode
EOF
		start_lacd -c "$D/lacd.conf" || continue
		client 1 dave@x.example pw-d maxfail 1
		client 2 erin@x.example pw-e maxfail 1
		client 3 frank@x.example pw-f maxfail 1
		client 4 mallory@x.example wrong maxfail 1
		client 5 rita@r.example pw-r maxfail 1
		before=$fails
		if [ $mode = user ]; then
			# dave: RFC 2868 -> b; erin: Cisco vpdn -> a; frank: accept, no
			# tunnel -> default a; mallory: wrong password; rita: not in RADIUS
			expect "radius user mode" 30 1=b 2=a 3=a 4=none 5=none
		else
			# the realm is looked up: x.example has no entry -> default a
			# (mallory then fails at the LNS); r.example -> b
			expect "radius domain mode" 30 1=a 2=a 3=a 4=none 5=b
		fi
		[ $fails = "$before" ] || dump_logs
		stop_clients; stop_lacd
	done
}

# --- robust: transparent mode under loss and LNS failures --------------------

bench_robust() {
	local N=10 c P M XP T0 i
	say "robust: transparent mode, $N clients, one LNS"
	netns $N
	CLIENT_USER=()
	count() { c=0; for i in $(seq 1 $N); do case "$(addr $i)" in 10.88.*) c=$((c + 1)) ;; esac; done; }
	wait_all() {	# label seconds
		for _ in $(seq 1 "$2"); do count; [ $c = $N ] && break; sleep 1; done
		count
		if [ $c = $N ]; then ok "$1: $c/$N sessions up"; else fail "$1: $c/$N sessions up"; dump_logs; fi
	}
	loss() {	# -I|-D probability
		iptables $1 INPUT -i lo -p udp --dport 1701 -m statistic --mode random --probability $2 -j DROP
		iptables $1 INPUT -i lo -p udp --sport 1701 -m statistic --mode random --probability $2 -j DROP
	}
	since() { tail -n +"$1" "$D/lacd.log"; }

	printf '%s\n' "$SECRET" > "$D/rb.secret"; chmod 600 "$D/rb.secret"
	start_lacd -i brlac -l 127.0.0.1 -S "$D/rb.secret" || return
	if tr '\0' ' ' < /proc/$LACD_PID/cmdline | grep -q "$SECRET"; then
		fail "robust: the tunnel secret is on lacd's command line"
	else
		ok "robust: the tunnel secret is not on lacd's command line"
	fi

	for i in $(seq 1 $N); do client $i lactest lacpass persist holdoff 3 maxfail 0; done
	wait_all "robust burst of $N clients" 20
	echo "    queue-full warnings: $(grep -c 'queue full' "$D/lacd.log")"

	for P in 0.05 0.3; do
		say "robust: $P loss each way, LNS sessions killed, clients redial"
		loss -I $P
		kill $(lns_pppd a) 2>/dev/null
		sleep 60
		count; echo "    during loss: $c/$N up, $(grep -c retransmit "$D/lacd.log") retransmits so far"
		loss -D $P
		wait_all "robust after $P loss" 30
	done

	say "robust: LNS restart"
	M=$(($(wc -l < "$D/lacd.log") + 1))
	lns_stop a; lns_start a
	wait_all "robust after LNS restart" 40
	since $M | grep -E 'tunnel (up|down)|StopCCN' | head -5 | sed 's/^/    /'

	say "robust: LNS hangs (SIGSTOP xl2tpd)"
	M=$(($(wc -l < "$D/lacd.log") + 1))
	XP=$(cat "$D/xl2tpd-a.pid")
	kill -STOP "$XP"; T0=$(date +%s)
	for _ in $(seq 1 200); do sleep 1; since $M | grep -q 'tunnel down' && break; done
	if since $M | grep -q 'tunnel down'; then
		ok "robust: hung LNS's tunnel declared down after $(($(date +%s) - T0)) s"
	else
		fail "robust: hung LNS's tunnel not declared down in 200 s"
	fi
	kill -CONT "$XP"
	wait_all "robust after the LNS resumes" 45

	echo "    warnings/errors in the lacd log:"
	grep -viE 'l2tp (tx|rx)|retransmit' "$D/lacd.log" | grep -iE 'warn|err|fail|full|timed' |
		sed 's/^[^a-z]*//' | sort | uniq -c | head | sed 's/^/    /'
	stop_clients; stop_lacd
}

# --- run ----------------------------------------------------------------------

lns_start a; lns_start b
[ $# -gt 0 ] || set -- steer radius robust
for b in "$@"; do
	case "$b" in
	steer|radius|robust) bench_$b ;;
	*) echo "bench.sh: unknown bench '$b' (steer, radius, robust)"; exit 1 ;;
	esac
done

[ $fails = 0 ] && echo "lacd bench: all passed" || echo "lacd bench: $fails failed"
[ $fails = 0 ]
