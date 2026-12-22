# SPDX-License-Identifier: GPL-2.0
# LuCI pages for the Metanoia VDSL on the DrayTek Vigor 2850: settings
# (/etc/config/vdsl) and line status.
include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI support for the Metanoia VDSL (Vigor 2850)
LUCI_DEPENDS:=+luci-base +metanoia-vdsl-config
LUCI_PKGARCH:=all

PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
