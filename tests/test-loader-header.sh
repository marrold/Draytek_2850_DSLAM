#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Test the first-boot hook that shrinks the DrayTek loader header
# (openwrt/target/linux/lantiq/xway/base-files/lib/preinit/79_draytek_loader_header)
# on a file standing in for the "loader" partition.  If the hook gets this
# wrong, DrayBoot refuses to start OpenWrt after the next sysupgrade.
#
# Runs the hook with busybox's sh, dd, grep and hexdump when busybox is
# installed (as on the router), otherwise with the host's.  Needs python3.
#
# usage: sh tests/test-loader-header.sh

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOOK=$ROOT/openwrt/target/linux/lantiq/xway/base-files/lib/preinit/79_draytek_loader_header
PY=${PYTHON:-python3}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fails=0
ok() { echo "ok: $*"; }
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }

# a tool directory: busybox applets if available, and a stand-in for mtd
mkdir -p "$T/bin"
SH=sh
if command -v busybox >/dev/null 2>&1; then
	for a in dd grep hexdump cat rm; do ln -s "$(command -v busybox)" "$T/bin/$a"; done
	SH="busybox sh"
fi
# mtd -q write FILE loader: write FILE at the start of the partition
cat > "$T/bin/mtd" <<EOF
#!/bin/sh
[ "\$1" = -q ] && shift
[ "\$1" = write ] && [ "\$3" = loader ] || exit 1
dd if="\$2" of="$T/loader" conv=notrunc 2>/dev/null
EOF
chmod +x "$T/bin/mtd"

# the hook, pointed at test files instead of the router's
cat > "$T/functions.sh" <<EOF
find_mtd_part() { [ "\$1" = loader ] && echo "$T/loader"; }
EOF
sed -e "s#/proc/device-tree/compatible#$T/compatible#" \
    -e "s#\\. /lib/functions\\.sh#. $T/functions.sh#" \
    -e 's#/tmp/loader\.blk#'"$T"'/loader.blk#g' "$HOOK" > "$T/hook"
grep -q "$T/compatible" "$T/hook" && grep -q "$T/functions.sh" "$T/hook" ||
	{ echo "FAIL: the hook no longer matches this test's substitutions"; exit 1; }

run_hook() {
	PATH="$T/bin:$PATH" $SH -c "boot_hook_add() { :; }; . '$T/hook'; draytek_loader_header"
}

# word sum of the 64 KB block == 0xffffffff, as DrayBoot checks it
block_ok() {
	"$PY" -I - "$1" <<'EOF'
import struct, sys
b = open(sys.argv[1], 'rb').read()[:0x10000]
sys.exit(0 if sum(struct.unpack('>16384I', b)) & 0xffffffff == 0xffffffff else 1)
EOF
}

# an installed loader partition: the first 64 KB of a .all from mkdraytek
head -c 20000 /dev/urandom > "$T/ldr.bin"
{ printf '\047\005\031\126'; head -c 200000 /dev/urandom; } > "$T/img.bin"
"$PY" -I "$ROOT/openwrt/scripts/mkdraytek.py" --loader "$T/ldr.bin" --image "$T/img.bin" \
	-o "$T/x.all" >/dev/null || { echo "FAIL: mkdraytek"; exit 1; }
fresh() { head -c 65536 "$T/x.all" > "$T/loader"; }

echo 'draytek,vigor2850 lantiq,xway' > "$T/compatible"

# 1. first boot after install: the header is replaced and the block passes
fresh
block_ok "$T/loader" && fail "the installed header already passes on its own (test is wrong)"
out=$(run_hook 2>&1)
case "$out" in *"shrinking loader header"*) ok "first boot: hook runs" ;; *) fail "first boot: no message ($out)" ;; esac
if block_ok "$T/loader"; then ok "first boot: loader block passes DrayBoot's check"; else fail "first boot: loader block fails DrayBoot's check"; fi
cmp -s -n 8 "$T/loader" "$T/x.all" && fail "first boot: words 0/1 unchanged"
[ "$(tail -c +9 "$T/loader" | head -c 65528 | md5sum)" = "$(tail -c +9 "$T/x.all" | head -c 65528 | md5sum)" ] &&
	ok "first boot: rest of the block unchanged" || fail "first boot: rest of the block changed"

# 2. later boots: nothing to do
cp "$T/loader" "$T/after"
out=$(run_hook 2>&1)
[ -z "$out" ] && cmp -s "$T/loader" "$T/after" && ok "second boot: no change" || fail "second boot: changed or printed ($out)"

# 3. another board: untouched
fresh
echo 'other,board lantiq,xway' > "$T/compatible"
run_hook >/dev/null 2>&1
cmp -s -n 65536 "$T/loader" "$T/x.all" && ok "other board: untouched" || fail "other board: written"
echo 'draytek,vigor2850 lantiq,xway' > "$T/compatible"

# 4. no OWRT stash (e.g. DrayOS's own loader slot): untouched
fresh
printf 'XXXX' | dd of="$T/loader" bs=1 seek=232 conv=notrunc 2>/dev/null
cp "$T/loader" "$T/before"
run_hook >/dev/null 2>&1
cmp -s "$T/loader" "$T/before" && ok "no stash: untouched" || fail "no stash: written"

# 5. no loader partition: nothing happens, no error
fresh
cat > "$T/functions.sh" <<EOF
find_mtd_part() { return 1; }
EOF
run_hook >/dev/null 2>&1 && cmp -s -n 65536 "$T/loader" "$T/x.all" &&
	ok "no loader partition: no-op" || fail "no loader partition"

[ $fails = 0 ] && echo "loader header: all passed" || echo "loader header: $fails failed"
[ $fails = 0 ]
