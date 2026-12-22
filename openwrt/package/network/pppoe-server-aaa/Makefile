# SPDX-License-Identifier: GPL-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=pppoe-server-aaa
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(INCLUDE_DIR)/package.mk

define Package/pppoe-server-aaa
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Authentication config for pppoe-server (local users, RADIUS)
  DEPENDS:=+rp-pppoe-server +ppp-mod-radius
  PKGARCH:=all
endef

define Package/pppoe-server-aaa/description
  Extends /etc/config/pppoe (OpenWrt's pppoe-server) with authentication:
  local users ('config user' sections -> /etc/ppp/chap-secrets) or RADIUS
  (radius_server / radius_secret / radius_acct), and the client DNS server.
  Writes the pppd options file and RADIUS client files, and restarts
  pppoe-server when they change.
endef

define Build/Compile
endef

define Package/pppoe-server-aaa/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/usr/sbin/pppoe-server-aaa $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/etc/init.d/pppoe-server-aaa $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/etc/uci-defaults/90-pppoe-server-aaa $(1)/etc/uci-defaults/
endef

$(eval $(call BuildPackage,pppoe-server-aaa))
