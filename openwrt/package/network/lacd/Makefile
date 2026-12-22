# SPDX-License-Identifier: GPL-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=lacd
PKG_RELEASE:=2
PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(INCLUDE_DIR)/package.mk

define Package/lacd
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Minimal PPPoE to L2TPv2 access concentrator (LAC)
  DEPENDS:=+kmod-pppoe +kmod-pppol2tp
endef

define Package/lacd/description
  Accepts PPPoE sessions on one interface and carries each to a configured
  L2TPv2 LNS, bridging the kernel PPPoE and L2TP channels
  (PPPIOCBRIDGECHAN).  Transparent mode: the LNS does LCP and authentication.
  Configured in /etc/config/lacd; status in /var/run/lacd.status.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR) CC="$(TARGET_CC)" CFLAGS="$(TARGET_CFLAGS)" \
		LDFLAGS="$(TARGET_LDFLAGS)"
endef

define Package/lacd/conffiles
/etc/config/lacd
endef

define Package/lacd/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/config $(1)/etc/init.d
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/lacd $(1)/usr/sbin/
	$(INSTALL_CONF) ./files/etc/config/lacd $(1)/etc/config/
	$(INSTALL_BIN) ./files/etc/init.d/lacd $(1)/etc/init.d/
endef

$(eval $(call BuildPackage,lacd))
