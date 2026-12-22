# SPDX-License-Identifier: GPL-2.0
include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI page for the PPPoE server (pppoe-server + local users / RADIUS)
LUCI_DEPENDS:=+luci-base +pppoe-server-aaa
LUCI_PKGARCH:=all

PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
