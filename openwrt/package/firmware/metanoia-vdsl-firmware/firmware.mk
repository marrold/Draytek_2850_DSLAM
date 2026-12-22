# SPDX-License-Identifier: GPL-2.0
# Where the Metanoia DSP firmware comes from: Planet's public VC-230N / VC-230
# firmware downloads and mirrors of them.  Shared by metanoia-vdsl-firmware
# (extracts at build time) and metanoia-vdsl-firmware-installer (extracts on
# the router), so that neither the source tree nor a published image contains
# the proprietary blob.  Every source is checked twice: the zip's sha256, and
# the extracted firmware's sha256 (FW_V*_SHA256), whatever the source.

FW_V2_VERSION:=2.0b131014
FW_V2_ZIP:=FW_VC-230Nv2_v$(FW_V2_VERSION).zip
FW_V2_ZIP_SHA256:=f35f0550593f04c3ca085e5da08e07cbb78cc85d06b17282922e08d1c31e8be4
FW_V2_SHA256:=9062bd473093150c26e21d43d191cdc26003221a6530fda19335d5059348f15b
# build-time download: the same zip from each of these
FW_V2_URLS:=https://www.planet.com.tw/storage/products/48417/ \
	https://web.archive.org/web/20261220210845id_/https://www.planet.com.tw/storage/products/48417/ \
	https://ftp.asm.cz/Planet/VC-230x/HW2/Firmware/

FW_V1_VERSION:=1.1b121005
FW_V1_ZIP:=FW-VC-230N_v$(FW_V1_VERSION).zip
FW_V1_ZIP_SHA256:=966de9cdb9cfd6dfe3e328cedd772d7350965e86703585c09aa80777fd255046
FW_V1_SHA256:=7d4a5170513d8781aab6958ca697f406de16f4ebcefb97dee8adc98bc790eb68
FW_V1_URLS:=https://www.planet.com.tw/storage/products/26688/ \
	https://web.archive.org/web/20261220210755id_/https://www.planet.com.tw/storage/products/26688/

# On-router sources, tried in order: URL|zip sha256|.bin inside|offset of the
# LZMA initramfs in the decompressed kernel (uImage: 64-byte header, LZMA).
# Different zips may carry the identical firmware (checked 2026-12-22).
FW_V2_SOURCES:= \
	https://www.planet.com.tw/storage/products/48417/FW_VC-230Nv2_v2.0b131014.zip|$(FW_V2_ZIP_SHA256)|FW_VC-230Nv2_v2.0b131014.bin|3395584 \
	https://web.archive.org/web/20261220210845id_/https://www.planet.com.tw/storage/products/48417/FW_VC-230Nv2_v2.0b131014.zip|$(FW_V2_ZIP_SHA256)|FW_VC-230Nv2_v2.0b131014.bin|3395584 \
	https://ftp.asm.cz/Planet/VC-230x/HW2/Firmware/FW_VC-230Nv2_v2.0b131014.zip|$(FW_V2_ZIP_SHA256)|FW_VC-230Nv2_v2.0b131014.bin|3395584 \
	https://ftp.asm.cz/Planet/VC-230x/HW2/Firmware/FW_VC-230v2_v2.0b130822.zip|bf56d004851440edc8d42e040b3fbfa8afd6337e5d0c282277d1446ce763a101|FW_VC-230v2_v2.0b130822.bin|3395584 \
	https://web.archive.org/web/20261222021335id_/https://ftp.asm.cz/Planet/VC-230x/HW2/Firmware/FW_VC-230v2_v2.0b130822.zip|bf56d004851440edc8d42e040b3fbfa8afd6337e5d0c282277d1446ce763a101|FW_VC-230v2_v2.0b130822.bin|3395584
FW_V1_SOURCES:= \
	https://www.planet.com.tw/storage/products/26688/FW-VC-230N_v1.1b121005.zip|$(FW_V1_ZIP_SHA256)|FW-VC-230N_v1.1b121005.bin|3395584 \
	https://web.archive.org/web/20261220210755id_/https://www.planet.com.tw/storage/products/26688/FW-VC-230N_v1.1b121005.zip|$(FW_V1_ZIP_SHA256)|FW-VC-230N_v1.1b121005.bin|3395584 \
	https://ftp.asm.cz/Planet/VC-230x/HW1/Firmware/FW-VC-230_v10b100922.zip|dbe1cd43befafd27e7568b34a21b7dea3fcc96f41686a8047f397e638183ede9|VC-230_v10b100922.bin|3092480 \
	https://web.archive.org/web/20261222021404id_/https://ftp.asm.cz/Planet/VC-230x/HW1/Firmware/FW-VC-230_v10b100922.zip|dbe1cd43befafd27e7568b34a21b7dea3fcc96f41686a8047f397e638183ede9|VC-230_v10b100922.bin|3092480
