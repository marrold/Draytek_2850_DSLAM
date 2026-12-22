#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Test vdsl-firmware-install (the on-router DSP firmware installer) and
# extract-fw.py (the build-time extractor) on a made-up firmware zip with the
# same structure as Planet's (tests/fakefw.py).  Downloads go to a stand-in
# for uclient-fetch that serves local files, so nothing is fetched.
#
# Needs busybox with unzip, unlzma and cpio (as on the router), and python3
# with the lzma module.
#
# usage: sh tests/test-firmware-install.sh

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PKG=$ROOT/openwrt/package/firmware
PY=${PYTHON:-python3}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fails=0
ok() { echo "ok: $*"; }
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }

for a in unzip unlzma cpio; do
	busybox $a --help >/dev/null 2>&1 || { echo "SKIP: needs busybox with $a"; exit 1; }
done

# two made-up firmware versions, and a zip with the same firmware as v2
set -- $("$PY" -I "$ROOT/tests/fakefw.py" "$T/v2" --seed 2 --offset 4096) || exit 1
V2_SUM=$1 V2_ZSUM=$2 V2_BIN=$3 V2_OFF=$4
set -- $("$PY" -I "$ROOT/tests/fakefw.py" "$T/v1" --seed 1 --offset 8192 --bin OLD.bin) || exit 1
V1_SUM=$1 V1_ZSUM=$2 V1_BIN=$3 V1_OFF=$4
cp -r "$T/v2" "$T/v2b"
"$PY" -I - "$T/v2b/fw.zip" <<'EOF' || exit 1
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1], 'a')
z.writestr('extra.txt', 'a different zip with the same firmware\n')
EOF
V2B_ZSUM=$(sha256sum "$T/v2b/fw.zip" | cut -d' ' -f1)
echo "not a firmware zip" > "$T/junk.zip"

# the installer as the package Makefile makes it; sources are tried in order:
# one that fails to download, one with the wrong checksum, then good ones
V2_SOURCES="fetch://missing|$V2_ZSUM|$V2_BIN|$V2_OFF fetch://$T/junk.zip|$V2_ZSUM|$V2_BIN|$V2_OFF fetch://$T/v2b/fw.zip|$V2B_ZSUM|$V2_BIN|$V2_OFF fetch://$T/v2/fw.zip|$V2_ZSUM|$V2_BIN|$V2_OFF"
V1_SOURCES="fetch://$T/v1/fw.zip|$V1_ZSUM|$V1_BIN|$V1_OFF"
sed -e "s#@FW_V2_VERSION@#9.9test#g" -e "s#@FW_V2_SHA256@#$V2_SUM#g" \
    -e "s#@FW_V2_SOURCES@#$V2_SOURCES#g" \
    -e "s#@FW_V1_VERSION@#1.1test#g" -e "s#@FW_V1_SHA256@#$V1_SUM#g" \
    -e "s#@FW_V1_SOURCES@#$V1_SOURCES#g" \
    "$PKG/metanoia-vdsl-firmware-installer/files/vdsl-firmware-install.in" > "$T/install"
if grep -n '@[A-Z0-9_]*@' "$T/install"; then
	echo "FAIL: placeholders this test doesn't fill (update the test and the package Makefile)"
	exit 1
fi

# stand-ins: uclient-fetch -q -T 60 -O OUT URL; logger
mkdir -p "$T/bin"
cat > "$T/bin/uclient-fetch" <<'EOF'
#!/bin/sh
out= url=
while [ $# -gt 0 ]; do
	case "$1" in -O) out=$2; shift ;; -q) ;; -T) shift ;; *) url=$1 ;; esac
	shift
done
echo "$url" >> "${FETCH_LOG:-/dev/null}"
f=${url#fetch://}
[ -f "$f" ] && cp "$f" "$out"
EOF
printf '#!/bin/sh\nexit 0\n' > "$T/bin/logger"
chmod +x "$T/bin/uclient-fetch" "$T/bin/logger"

FW=$T/fw
inst() { PATH="$T/bin:$PATH" VDSL_FW_DIR=$FW FETCH_LOG=$T/fetch.log sh "$T/install" "$@" 2>&1; }
has() { [ -f "$FW/$1" ] && [ "$(sha256sum "$FW/$1" | cut -d' ' -f1)" = "$2" ]; }
link() { [ "$(readlink "$FW/firmware_package.b" 2>/dev/null)" = "$1" ]; }

# 1. download: skips the failed and the wrong source, takes the next good one
rm -rf "$FW" "$T/fetch.log"
out=$(inst v2); rc=$?
if [ $rc = 0 ] && has firmware_package_v9.9test.b "$V2_SUM"; then ok "download v2: installed"; else fail "download v2 (rc $rc): $out"; fi
[ "$(wc -l < "$T/fetch.log")" = 3 ] && ok "download v2: fell back past two bad sources to the third" ||
	fail "download v2: tried $(wc -l < "$T/fetch.log") sources, expected 3"
link firmware_package_v9.9test.b && ok "download v2: default link" || fail "download v2: default link"

# 2. already installed: nothing downloaded
rm -f "$T/fetch.log"
out=$(inst v2)
case "$out" in *"already installed"*) [ ! -s "$T/fetch.log" ] && ok "already installed: no download" || fail "already installed: downloaded" ;;
	*) fail "already installed: $out" ;; esac

# 3. a corrupted install is replaced
echo broken > "$FW/firmware_package_v9.9test.b"
out=$(inst v2)
has firmware_package_v9.9test.b "$V2_SUM" && ok "corrupted file replaced" || fail "corrupted file: $out"

# 4. all: v1 as well; the link stays on v2
out=$(inst all)
has firmware_package_v1.1test.b "$V1_SUM" && link firmware_package_v9.9test.b &&
	ok "all: v1 installed, link on v2" || fail "all: $out"

# 5. --file with each kind of input
for case in "zip v2:$T/v2/fw.zip:firmware_package_v9.9test.b:$V2_SUM" \
            "second zip, same v2 firmware:$T/v2b/fw.zip:firmware_package_v9.9test.b:$V2_SUM" \
            "zip v1:$T/v1/fw.zip:firmware_package_v1.1test.b:$V1_SUM" \
            "extracted .b:$T/v2/firmware_package.b:firmware_package_v9.9test.b:$V2_SUM"; do
	IFS=: read -r name file outf sum <<EOF
$case
EOF
	rm -rf "$FW"
	out=$(inst --file "$file"); rc=$?
	[ $rc = 0 ] && has "$outf" "$sum" && ok "--file $name" || fail "--file $name (rc $rc): $out"
done
rm -rf "$FW"
out=$(inst --file "$T/v1/fw.zip")
link firmware_package_v1.1test.b && ok "--file: link to the only version" || fail "--file: link ($out)"

# 6. refusals
rm -rf "$FW"
out=$(inst --file "$T/junk.zip"); rc=$?
[ $rc != 0 ] && [ ! -d "$FW" -o -z "$(ls -A "$FW" 2>/dev/null)" ] && case "$out" in *"neither a known"*) true ;; *) false ;; esac &&
	ok "--file unknown: refused" || fail "--file unknown (rc $rc): $out"
out=$(inst --file "$T/nonexistent"); rc=$?
[ $rc != 0 ] && ok "--file missing: refused" || fail "--file missing (rc $rc): $out"
out=$(inst v3); rc=$?
[ $rc != 0 ] && case "$out" in *usage*) true ;; *) false ;; esac && ok "bad argument: usage" || fail "bad argument (rc $rc): $out"

# 7. a zip whose firmware doesn't match is refused (corrupt inside, right zip sum)
sed -e "s#@FW_V2_VERSION@#9.9test#g" -e "s#@FW_V2_SHA256@#$V1_SUM#g" \
    -e "s#@FW_V2_SOURCES@#fetch://$T/v2/fw.zip|$V2_ZSUM|$V2_BIN|$V2_OFF#g" \
    -e "s#@FW_V1_VERSION@#1.1test#g" -e "s#@FW_V1_SHA256@#0#g" -e "s#@FW_V1_SOURCES@##g" \
    "$PKG/metanoia-vdsl-firmware-installer/files/vdsl-firmware-install.in" > "$T/install"
rm -rf "$FW"
out=$(inst v2); rc=$?
[ $rc != 0 ] && [ ! -f "$FW/firmware_package_v9.9test.b" ] && ok "wrong firmware inside a known zip: refused" ||
	fail "wrong firmware inside a known zip (rc $rc): $out"
ls -d /tmp/vdsl-fw.* >/dev/null 2>&1 && fail "left a /tmp/vdsl-fw.* directory behind" || ok "no temporary files left"

# 8. extract-fw.py, the build-time extractor, on the same zips
for v in v2 v1; do
	eval sum=\$$(echo $v | tr a-z A-Z)_SUM
	if "$PY" -I "$PKG/metanoia-vdsl-firmware/extract-fw.py" "$T/$v/fw.zip" "$T/x-$v.b" --sha256 "$sum" >/dev/null; then
		ok "extract-fw.py $v"
	else
		fail "extract-fw.py $v"
	fi
done
"$PY" -I "$PKG/metanoia-vdsl-firmware/extract-fw.py" "$T/v2/fw.zip" "$T/x.b" --sha256 "$V1_SUM" >/dev/null 2>&1 &&
	fail "extract-fw.py accepted the wrong checksum" || ok "extract-fw.py: wrong checksum refused"

[ $fails = 0 ] && echo "firmware install: all passed" || echo "firmware install: $fails failed"
[ $fails = 0 ]
