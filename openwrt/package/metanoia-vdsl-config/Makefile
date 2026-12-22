# SPDX-License-Identifier: GPL-2.0
# Config and init glue for the Metanoia VDSL (firmware: metanoia-vdsl-firmware).
include $(TOPDIR)/rules.mk

PKG_NAME:=metanoia-vdsl-config
PKG_RELEASE:=2
PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(INCLUDE_DIR)/package.mk

define Package/metanoia-vdsl-config
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Metanoia VDSL config and bring-up (CO/CPE)
  DEPENDS:=+metanoia-ctl
endef

define Package/metanoia-vdsl-config/description
  The VDSL2 line on the DrayTek Vigor 2850: UCI config (/etc/config/vdsl),
  init bring-up (firmware, band plan, profiles, rates, connect) for CO or CPE
  mode, a line-state monitor, and first-boot defaults (VDSL port bridged with
  the LAN; VLAN 10 / interface 'vdsl' / firewall zone 'vdsl' ready for a PPPoE
  server or the LAC).  Switch, interfaces, firewall, PPPoE and LAC are native
  config.  The DSP firmware comes from the metanoia-vdsl-firmware package
  (built in) or metanoia-vdsl-firmware-installer (downloaded on the router).
endef

define Package/metanoia-vdsl-config/conffiles
/etc/config/vdsl
endef

define Build/Compile
endef

define Package/metanoia-vdsl-config/install
	$(CP) ./files/* $(1)/
	chmod 0755 $(1)/etc/init.d/vdsl \
		$(1)/usr/sbin/vdsl-monitor $(1)/usr/sbin/vdsl-quicksetup \
		$(1)/etc/uci-defaults/95-vigor2850-defaults \
		$(1)/etc/uci-defaults/97-vdsl-split-migrate
endef

$(eval $(call BuildPackage,metanoia-vdsl-config))
