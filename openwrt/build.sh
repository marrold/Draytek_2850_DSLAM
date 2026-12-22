#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Build the Vigor 2850 OpenWrt image from scratch on a Debian/Ubuntu host.
# Our sources (this directory) are expected at $V (default /work/vigor/openwrt);
# the OpenWrt tree is cloned/updated at $WORK/openwrt (default /work/openwrt).
#   PUBLIC=1        an image that may be published: no proprietary DSP firmware
#                   (see the PUBLIC block below)
#   WORK, OPENWRT_REPO, OPENWRT_REF   where / what to clone (CI uses these)
#   SKIP_DEPS=1     don't apt-get the host packages
set -ex
V=${V:-/work/vigor/openwrt}
WORK=${WORK:-/work}
OPENWRT_REPO=${OPENWRT_REPO:-https://git.openwrt.org/openwrt/openwrt.git}
# the OpenWrt commit everything was tested on (openwrt-24.10, kernel 6.6.163);
# a branch or tag name works too
OPENWRT_REF=${OPENWRT_REF:-7591ac628475a6e0cd37601a8b6d12d335ff6818}
export DEBIAN_FRONTEND=noninteractive FORCE_UNSAFE_CONFIGURE=1
SUDO=; [ "$(id -u)" = 0 ] || SUDO=sudo
if [ "${SKIP_DEPS:-0}" != 1 ]; then
	$SUDO apt-get update -q
	$SUDO apt-get install -yq build-essential clang flex bison g++ gawk gcc-multilib g++-multilib gettext git libncurses-dev libssl-dev python3-setuptools python3-dev rsync swig unzip zlib1g-dev file wget
fi
mkdir -p "$WORK"
cd "$WORK"
if [ ! -d openwrt ]; then
	case "$OPENWRT_REF" in
	[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]*)	# a commit
		git init -q openwrt
		git -C openwrt remote add origin "$OPENWRT_REPO"
		git -C openwrt fetch -q --depth 1 origin "$OPENWRT_REF"
		git -C openwrt checkout -q FETCH_HEAD ;;
	*)	git clone -b "$OPENWRT_REF" --depth 1 "$OPENWRT_REPO" openwrt ;;
	esac
fi
cd openwrt
[ -d feeds/packages ] || { ./scripts/feeds update -a && ./scripts/feeds install -a; }
# STAGE=clone: stop here (the CI builder image normalises mtimes in between)
[ "${STAGE:-}" = clone ] && exit 0

# our packages
for p in kernel/metanoia-vdsl utils/metanoia-ctl metanoia-vdsl-config \
	 firmware/metanoia-vdsl-firmware firmware/metanoia-vdsl-firmware-installer \
	 network/lacd network/pppoe-server-aaa \
	 luci-app-vdsl luci-app-pppoe-server luci-app-lacd; do
	mkdir -p package/$p
	rsync -a --delete $V/package/$p/ package/$p/
done
# board support
cp $V/target/linux/lantiq/dts/danube_draytek_vigor2850.dts target/linux/lantiq/files/arch/mips/boot/dts/lantiq/
cp $V/target/linux/lantiq/patches-6.6/95[0-9]-*.patch target/linux/lantiq/patches-6.6/
rsync -a $V/target/linux/lantiq/xway/base-files/ target/linux/lantiq/xway/base-files/
cp $V/scripts/mkdraytek.py scripts/
# (re)place the Device/ definition in danube.mk
python3 - "$V/target/linux/lantiq/image/danube.mk.vigor2850-snippet" <<'EOF'
import sys
p = 'target/linux/lantiq/image/danube.mk'
s = open(p).read()
snip = open(sys.argv[1]).read()
snip = snip[snip.index('VIGOR2850_LOADER_CMDLINE'):]
start = s.find('VIGOR2850_LOADER_CMDLINE')
if start < 0:
    start = s.find('define Device/draytek_vigor2850')
if start >= 0:
    end = s.index('TARGET_DEVICES += draytek_vigor2850', start)
    end = s.index('\n', end) + 1
    s = s[:start] + snip + s[end:]
else:
    s += '\n' + snip
open(p, 'w').write(s)
EOF

# always start from build.config (deterministic; KEEP_CONFIG=1 keeps a hand-edited .config)
[ "${KEEP_CONFIG:-0}" = 1 ] && [ -f .config ] || cp $V/build.config .config
make defconfig
# PUBLIC=1: an image (and package feed) that may be published.  The Metanoia
# DSP firmware is proprietary: don't build it at all (no download, no ipk in
# bin/), and add the on-router installer that fetches it from Planet instead.
fwsel() { sed -i '/^\(# \)\?CONFIG_PACKAGE_metanoia-vdsl-firmware\(-v1\|-installer\)\?[= ]/d' .config; }
if [ "${PUBLIC:-0}" = 1 ]; then
	fwsel
	cat >> .config <<EOC
# CONFIG_PACKAGE_metanoia-vdsl-firmware is not set
# CONFIG_PACKAGE_metanoia-vdsl-firmware-v1 is not set
CONFIG_PACKAGE_metanoia-vdsl-firmware-installer=y
EOC
	make defconfig
	! grep -qE '^CONFIG_PACKAGE_metanoia-vdsl-firmware(-v1)?=' .config ||
		{ echo "PUBLIC build: the proprietary firmware is still selected" >&2; exit 1; }
	rm -f bin/packages/*/*/metanoia-vdsl-firmware_* bin/packages/*/*/metanoia-vdsl-firmware-v1_*
else
	fwsel
	cat >> .config <<EOC
CONFIG_PACKAGE_metanoia-vdsl-firmware=y
CONFIG_PACKAGE_metanoia-vdsl-firmware-v1=m
# CONFIG_PACKAGE_metanoia-vdsl-firmware-installer is not set
EOC
	make defconfig
fi
# STAGE=toolchain: stop after host tools + toolchain (for the CI builder image)
if [ "${STAGE:-}" = toolchain ]; then
	make -j$(nproc) tools/install toolchain/install || make -j1 V=s tools/install toolchain/install
	echo TOOLCHAIN-DONE
	exit 0
fi
make -j$(nproc) download
make -j$(nproc) || make -j1 V=s
ls -la bin/targets/lantiq/xway/
echo BUILD-DONE
