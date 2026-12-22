# SPDX-License-Identifier: GPL-2.0
# On-router installer for the Metanoia DSP firmware, for published images that
# can't contain it (OpenWrt does the same for non-redistributable firmware,
# e.g. the Lantiq VRX200 vectoring installer).  The firmware is downloaded
# from Planet (Wayback fallback) and extracted on the router; the URLs and
# hashes come from ../metanoia-vdsl-firmware/firmware.mk.
include $(TOPDIR)/rules.mk
include $(CURDIR)/../metanoia-vdsl-firmware/firmware.mk

PKG_NAME:=metanoia-vdsl-firmware-installer
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(INCLUDE_DIR)/package.mk

define Package/metanoia-vdsl-firmware-installer
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=Download and install the Metanoia VDSL DSP firmware on the router
  DEPENDS:=+uclient-fetch +ca-bundle
  PKGARCH:=all
endef

define Package/metanoia-vdsl-firmware-installer/description
  vdsl-firmware-install fetches a Planet VC-230N/VC-230 firmware zip (Planet,
  the Wayback Machine, mirrors; or a local file), checks it, and extracts the
  Metanoia DSP firmware (v2 2.0b131014, optional v1) into
  /lib/firmware/metanoia, kept across sysupgrades.  Needs busybox unzip,
  unlzma and cpio.  For images that don't include metanoia-vdsl-firmware.
endef

define Build/Compile
	sed -e 's#@FW_V2_VERSION@#$(FW_V2_VERSION)#g' -e 's#@FW_V2_SHA256@#$(FW_V2_SHA256)#g' \
	    -e 's#@FW_V2_SOURCES@#$(strip $(FW_V2_SOURCES))#g' \
	    -e 's#@FW_V1_VERSION@#$(FW_V1_VERSION)#g' -e 's#@FW_V1_SHA256@#$(FW_V1_SHA256)#g' \
	    -e 's#@FW_V1_SOURCES@#$(strip $(FW_V1_SOURCES))#g' \
	    ./files/vdsl-firmware-install.in > $(PKG_BUILD_DIR)/vdsl-firmware-install
	! grep -n '@[A-Z0-9_]*@' $(PKG_BUILD_DIR)/vdsl-firmware-install
endef

define Package/metanoia-vdsl-firmware-installer/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/lib/upgrade/keep.d
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/vdsl-firmware-install $(1)/usr/sbin/
	$(INSTALL_DATA) ./files/keep.d $(1)/lib/upgrade/keep.d/metanoia-vdsl-firmware
endef

$(eval $(call BuildPackage,metanoia-vdsl-firmware-installer))
