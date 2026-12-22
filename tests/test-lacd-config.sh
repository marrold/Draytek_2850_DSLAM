#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Test lacd's configuration checks with "lacd -t" (check, print the mode,
# exit): lacd built for the host, no root, no network.  A value lacd doesn't
# know must stop it, not quietly pick another mode.
#
# usage: sh tests/test-lacd-config.sh

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=$ROOT/openwrt/package/network/lacd/src
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fails=0
ok() { echo "ok: $*"; }
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }

cc -O2 -w -o "$T/lacd" "$SRC/lacd.c" "$SRC/md5.c" || { echo "FAIL: lacd build"; exit 1; }

TWO="lns a 192.0.2.1 1701
secret a s1
lns b 192.0.2.2
secret b s2
domain a a.example
domain b b.example"
ONE="lns isp 192.0.2.1
secret isp s1"
RAD="radius_server 127.0.0.1 1812
radius_secret testing123"

# accept LABEL CONFIG EXPECTED-TEXT: lacd -t succeeds and prints the text
accept() {
	printf '%s\n' "$2" > "$T/conf"
	if out=$("$T/lacd" -t -i eth0 -c "$T/conf" 2>&1); then
		case "$out" in *"$3"*) ok "$1: $3" ;; *) fail "$1: expected '$3', got: $out" ;; esac
	else
		fail "$1: refused: $out"
	fi
}
# refuse LABEL CONFIG EXPECTED-TEXT: lacd -t fails with the text
refuse() {
	printf '%s\n' "$2" > "$T/conf"
	if out=$("$T/lacd" -t -i eth0 -c "$T/conf" 2>&1); then
		fail "$1: accepted: $out"
	else
		case "$out" in *"$3"*) ok "$1: refused ($3)" ;; *) fail "$1: refused, but expected '$3', got: $out" ;; esac
	fi
}

accept "two LNSes, no auth line" "$TWO" "steering (CHAP)"
accept "auth auto" "auth auto
$TWO" "steering (CHAP)"
accept "auth chap" "auth chap
$ONE" "steering (CHAP)"
accept "auth chap-only" "auth chap-only
$TWO" "steering (CHAP only)"
accept "auth pap" "auth pap
$TWO" "steering (PAP)"
accept "one LNS, no auth line" "$ONE" "default isp, transparent"
accept "auth transparent" "auth transparent
$ONE" "transparent"
accept "default reject" "$TWO
default reject" "default reject"
accept "RADIUS user mode" "$TWO
$RAD
radius_mode user" "RADIUS (per user)"
accept "RADIUS domain mode" "$TWO
$RAD
radius_mode domain" "RADIUS (domain lookup)"
accept "RADIUS without an LNS" "$RAD
default reject" "0 LNS"
accept "comments and blank lines" "# a comment

$ONE" "transparent"

refuse "unknown auth value" "auth bogus
$TWO" "auth is auto, chap, chap-only, pap or transparent"
refuse "auth that only starts with chap" "auth chapx
$TWO" "auth is auto"
refuse "unknown radius_mode" "$TWO
$RAD
radius_mode realm" "radius_mode is user or domain"
refuse "RADIUS without a secret" "$TWO
radius_server 127.0.0.1" "without radius_secret"
refuse "RADIUS with auth transparent" "auth transparent
$ONE
$RAD" "RADIUS steering needs local authentication"
refuse "transparent, two LNSes, no default" "auth transparent
$TWO" "transparent mode needs a default LNS"
refuse "unknown key" "$ONE
colour blue" "bad line"
refuse "secret for an unknown LNS" "$ONE
secret other s" "bad line"
refuse "default to an unknown LNS" "$ONE
default other" "bad line"
refuse "bad RADIUS address" "$TWO
radius_server radius.example
radius_secret x" "bad line"

[ $fails = 0 ] && echo "lacd config: all passed" || echo "lacd config: $fails failed"
[ $fails = 0 ]
