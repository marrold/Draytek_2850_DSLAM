#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Run every test that needs no router and no OpenWrt tree (a few seconds).
# CI runs this on every push and pull request (.github/workflows/test.yml).
#
# Needs python3 (with lzma), busybox (unzip, unlzma, cpio), a C compiler and
# make; shellcheck and node are used when installed.
#
# usage: sh tests/run.sh

cd "$(dirname "$0")/.." || exit 1
failed=
for t in "python3 -I tests/test_mkdraytek.py" \
         "sh tests/test-loader-header.sh" \
         "sh tests/test-firmware-install.sh" \
         "sh tests/test-lacd-config.sh" \
         "sh tests/test-static.sh"; do
	echo "=== $t"
	$t 2>&1 || failed="$failed
  $t"
	echo
done
if [ -n "$failed" ]; then
	echo "FAILED:$failed"
	exit 1
fi
echo "all tests passed"
