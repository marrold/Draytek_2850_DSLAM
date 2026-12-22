# SPDX-License-Identifier: GPL-2.0
# OpenWrt package: Metanoia MT2301/MT3301 VDSL2 kernel driver (CO/CPE).
# UNTESTED - see cisco-project/vigor2850/.
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=metanoia-vdsl
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0
PKG_MAINTAINER:=cisco-project

include $(INCLUDE_DIR)/package.mk

define KernelPackage/metanoia-vdsl
  SUBMENU:=Network Devices
  TITLE:=Metanoia MT2301/MT3301 VDSL2 (CO/CPE)
  DEPENDS:=@TARGET_lantiq
  FILES:=$(PKG_BUILD_DIR)/metanoia_vdsl.ko
  AUTOLOAD:=$(call AutoLoad,91,metanoia_vdsl)
endef

define KernelPackage/metanoia-vdsl/description
  Driver for the Metanoia MT2301 DMT + MT3301 AFE VDSL2 chipset on the SoC
  local bus (EBU), supporting both CO (exchange) and CPE modes.
  Ported from the GPL Planet VC-230N vdsl.ko. Untested - no hardware yet.
endef

EXTRA_KCONFIG:=

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(KERNEL_MAKE) M=$(PKG_BUILD_DIR) modules
endef

$(eval $(call KernelPackage,metanoia-vdsl))
