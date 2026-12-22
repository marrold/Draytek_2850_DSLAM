# SPDX-License-Identifier: GPL-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=metanoia-ctl
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(INCLUDE_DIR)/package.mk

define Package/metanoia-ctl
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Metanoia VDSL control tool (firmware load, CO/CPE)
  DEPENDS:=+kmod-metanoia-vdsl
endef

define Package/metanoia-ctl/description
  Loads the Metanoia DSP firmware package and selects CO/CPE mode via /dev/vdsl.
  Untested - no hardware yet.
endef

# the tool includes the driver's uapi header
TARGET_CFLAGS += -I$(STAGING_DIR)/usr/include

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
	$(CP) ../../kernel/metanoia-vdsl/src/metanoia_vdsl.h $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -I$(PKG_BUILD_DIR) \
		-o $(PKG_BUILD_DIR)/metanoia-ctl $(PKG_BUILD_DIR)/metanoia-ctl.c
endef

define Package/metanoia-ctl/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/metanoia-ctl $(1)/usr/sbin/
endef

$(eval $(call BuildPackage,metanoia-ctl))
