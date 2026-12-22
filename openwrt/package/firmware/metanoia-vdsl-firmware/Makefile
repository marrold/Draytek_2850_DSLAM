# SPDX-License-Identifier: GPL-2.0
#
# Metanoia MT2301/MT3301 VDSL2 DSP firmware packages (CO + CPE images and the
# host-side MIB map), fetched from Planet's public VC-230N firmware downloads
# at build time and extracted from their initramfs.  The blobs themselves are
# proprietary and are never stored in this tree; only the URLs and hashes are.
#
#   metanoia-vdsl-firmware     Planet VC-230Nv2 2.0b131014 (default).  Trains
#                              with third-party CPEs (e.g. DrayTek Vigor 130).
#   metanoia-vdsl-firmware-v1  Planet VC-230N 1.1b121005.  Trains with the
#                              Planet extender but not with the Vigor 130.
# Selected at run time with vdsl.global.firmware (v2 | v1).
include $(TOPDIR)/rules.mk

include $(CURDIR)/firmware.mk

PKG_NAME:=metanoia-vdsl-firmware
PKG_VERSION:=$(FW_V2_VERSION)
PKG_RELEASE:=1

PKG_SOURCE:=$(FW_V2_ZIP)
PKG_SOURCE_URL:=$(FW_V2_URLS)
PKG_HASH:=$(FW_V2_ZIP_SHA256)
FW_HASH:=$(FW_V2_SHA256)

V1_VERSION:=$(FW_V1_VERSION)
V1_SOURCE:=$(FW_V1_ZIP)
V1_FW_HASH:=$(FW_V1_SHA256)

PKG_LICENSE:=Proprietary
PKG_MAINTAINER:=cisco-project

include $(INCLUDE_DIR)/package.mk

define Download/planet-v1
  FILE:=$(V1_SOURCE)
  URL:=$(FW_V1_URLS)
  HASH:=$(FW_V1_ZIP_SHA256)
endef
$(eval $(call Download,planet-v1))

define Package/metanoia-vdsl-firmware/Default
  SECTION:=firmware
  CATEGORY:=Firmware
endef

define Package/metanoia-vdsl-firmware
  $(call Package/metanoia-vdsl-firmware/Default)
  TITLE:=Metanoia VDSL2 DSP firmware (Planet VC-230Nv2 v$(PKG_VERSION), default)
endef

define Package/metanoia-vdsl-firmware/description
  DSP firmware for the Metanoia MT2301/MT3301 VDSL2 chip (CO and CPE modes),
  extracted at build time from Planet's VC-230Nv2 firmware download.
  Installed as firmware_package_v2.0b131014.b; firmware_package.b links to it.
  Proprietary: redistribution of the built package may be restricted.
endef

define Package/metanoia-vdsl-firmware-v1
  $(call Package/metanoia-vdsl-firmware/Default)
  TITLE:=Metanoia VDSL2 DSP firmware (Planet VC-230N v$(V1_VERSION), alternative)
  VERSION:=$(V1_VERSION)-r$(PKG_RELEASE)
endef

define Package/metanoia-vdsl-firmware-v1/description
  The older Planet VC-230N v$(V1_VERSION) DSP firmware, selectable with
  vdsl.global.firmware=v1.  Proprietary, as above.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
endef

define Build/Compile
	python3 -I $(CURDIR)/extract-fw.py $(DL_DIR)/$(PKG_SOURCE) \
		$(PKG_BUILD_DIR)/firmware_package_v$(PKG_VERSION).b --sha256 $(FW_HASH)
	python3 -I $(CURDIR)/extract-fw.py $(DL_DIR)/$(V1_SOURCE) \
		$(PKG_BUILD_DIR)/firmware_package_v$(V1_VERSION).b --sha256 $(V1_FW_HASH)
endef

define Package/metanoia-vdsl-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware/metanoia
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/firmware_package_v$(PKG_VERSION).b $(1)/lib/firmware/metanoia/
	$(LN) firmware_package_v$(PKG_VERSION).b $(1)/lib/firmware/metanoia/firmware_package.b
endef

define Package/metanoia-vdsl-firmware-v1/install
	$(INSTALL_DIR) $(1)/lib/firmware/metanoia
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/firmware_package_v$(V1_VERSION).b $(1)/lib/firmware/metanoia/
endef

$(eval $(call BuildPackage,metanoia-vdsl-firmware))
$(eval $(call BuildPackage,metanoia-vdsl-firmware-v1))
