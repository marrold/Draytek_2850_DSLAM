#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Checks that need no router and no OpenWrt tree:
#   - shell scripts parse (sh -n / bash -n), and shellcheck finds no errors
#   - Python files compile
#   - LuCI views parse (needs node; skipped without it)
#   - lacd and metanoia-ctl build on the host with -Werror
#   - the firmware source list in firmware.mk is well formed, and the
#     installer package fills every placeholder in vdsl-firmware-install.in
#
# usage: sh tests/test-static.sh

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fails=0
ok() { echo "ok: $*"; }
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }
skip() { echo "skip: $*"; }

# --- shell -----------------------------------------------------------------
# files with a sh/bash shebang, plus scripts that are sourced (no shebang)
find openwrt tests tools .github -type f ! -name '*.md' ! -name '*.py' ! -name '*.js' \
	! -name '*.json' ! -name '*.c' ! -name '*.h' ! -name Makefile ! -name '*.mk' > "$T/files"
: > "$T/sh"; : > "$T/bash"
while read -r f; do
	case "$(head -c 64 "$f" | head -1)" in
	'#!/bin/bash'*|'#!/usr/bin/env bash'*) echo "$f" >> "$T/bash" ;;
	'#!/bin/sh'*) echo "$f" >> "$T/sh" ;;
	esac
done < "$T/files"
find openwrt/target/linux/lantiq/xway/base-files/etc/board.d \
	openwrt/target/linux/lantiq/xway/base-files/lib/preinit -type f >> "$T/sh"
sort -u -o "$T/sh" "$T/sh"

n=0
while read -r f; do
	sh -n "$f" 2>"$T/err" || fail "sh -n $f: $(cat "$T/err")"; n=$((n + 1))
done < "$T/sh"
while read -r f; do
	bash -n "$f" 2>"$T/err" || fail "bash -n $f: $(cat "$T/err")"; n=$((n + 1))
done < "$T/bash"
ok "$n shell scripts parse"

if command -v shellcheck >/dev/null 2>&1; then
	# errors only; OpenWrt's init scripts and sourced files are sh
	# shellcheck disable=SC2046
	if shellcheck -S error -s sh $(cat "$T/sh") > "$T/sc" 2>&1 &&
	   { [ ! -s "$T/bash" ] || shellcheck -S error -s bash $(cat "$T/bash") >> "$T/sc" 2>&1; }; then
		ok "shellcheck: no errors"
	else
		fail "shellcheck:"; cat "$T/sc"
	fi
else
	skip "shellcheck not installed"
fi

# --- python ----------------------------------------------------------------
n=0
for f in $(find openwrt tests tools drayboot -name '*.py' -not -path '*/__pycache__/*'); do
	python3 -I -c 'import sys; compile(open(sys.argv[1]).read(), sys.argv[1], "exec")' "$f" 2>"$T/err" ||
		fail "python $f: $(cat "$T/err")"
	n=$((n + 1))
done
ok "$n Python files compile"

# --- LuCI views ------------------------------------------------------------
# a view is the body of a function (it ends with "return view.extend(...)"),
# so compile it as one; nothing is run
if command -v node >/dev/null 2>&1; then
	n=0
	for f in $(find openwrt/package -path '*/htdocs/*' -name '*.js'); do
		node -e 'new Function(require("fs").readFileSync(process.argv[1], "utf8"))' "$f" 2>"$T/err" ||
			fail "js $f: $(head -5 "$T/err")"
		n=$((n + 1))
	done
	ok "$n LuCI views parse"
else
	skip "node not installed: LuCI views not checked"
fi

# --- C, built for the host -------------------------------------------------
# -Wno-address-of-packed-member: glibc's sockaddr_pppox is packed; the casts
# to struct sockaddr are what the kernel API expects
CW="-O2 -Wall -Wextra -Werror -Wno-address-of-packed-member"
L=openwrt/package/network/lacd/src
if cc $CW -o "$T/lacd" $L/lacd.c $L/md5.c 2>"$T/err"; then
	"$T/lacd" 2>&1 | grep -q '^usage: lacd' && ok "lacd builds and starts" || fail "lacd: no usage message"
else
	fail "lacd build:"; cat "$T/err"
fi
if cc $CW -Iopenwrt/package/kernel/metanoia-vdsl/src -o "$T/mctl" \
	openwrt/package/utils/metanoia-ctl/src/metanoia-ctl.c 2>"$T/err"; then
	"$T/mctl" 2>&1 | grep -q '^usage: metanoia-ctl' && ok "metanoia-ctl builds and starts" || fail "metanoia-ctl: no usage message"
else
	fail "metanoia-ctl build:"; cat "$T/err"
fi

# --- firmware sources ------------------------------------------------------
FWMK=openwrt/package/firmware/metanoia-vdsl-firmware/firmware.mk
cat > "$T/show.mk" <<EOF
include $ROOT/$FWMK
\$(info V2 \$(FW_V2_SHA256) \$(strip \$(FW_V2_SOURCES)))
\$(info V1 \$(FW_V1_SHA256) \$(strip \$(FW_V1_SOURCES)))
all: ;
EOF
if make -s -f "$T/show.mk" > "$T/src" 2>"$T/err"; then
	bad=0 n=0
	while read -r v fsum srcs; do
		echo "$fsum" | grep -qE '^[0-9a-f]{64}$' || { fail "$v: firmware sha256 '$fsum'"; bad=1; }
		[ -n "$srcs" ] || { fail "$v: no sources"; bad=1; }
		for s in $srcs; do
			n=$((n + 1))
			echo "$s" | grep -qE '^https://[^|]+\.zip\|[0-9a-f]{64}\|[^|/]+\.bin\|[0-9]+$' ||
				{ fail "$v: malformed source: $s"; bad=1; }
		done
	done < "$T/src"
	[ $bad = 0 ] && ok "firmware.mk: $n sources well formed"
else
	fail "firmware.mk: $(cat "$T/err")"
fi

IN=openwrt/package/firmware/metanoia-vdsl-firmware-installer/files/vdsl-firmware-install.in
MK=openwrt/package/firmware/metanoia-vdsl-firmware-installer/Makefile
missing=
for p in $(grep -o '@[A-Z0-9_]*@' $IN | sort -u); do
	grep -q "s#$p#" $MK || missing="$missing $p"
done
[ -z "$missing" ] && ok "installer: every placeholder is filled by the Makefile" ||
	fail "installer: the Makefile doesn't fill$missing"

[ $fails = 0 ] && echo "static: all passed" || echo "static: $fails failed"
[ $fails = 0 ]
