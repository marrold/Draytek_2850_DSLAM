/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Metanoia MT2301/MT3301 VDSL2 driver - userspace ABI.
 *
 * Derived from the GPL Metanoia driver shipped in Planet VC-230N firmware
 * (vdsl.ko, "license=GPL", author "Ian") and from DrayTek Vigor 2850 DrayOS,
 * both analysed by decompilation.  See cisco-project/vigor2850/.
 *
 * UNTESTED: no hardware yet.  ioctl numbers and the frame layout are taken
 * from the reference driver; verify against a board before trusting.
 */
#ifndef _METANOIA_VDSL_H
#define _METANOIA_VDSL_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define MT_MAX_FRAME		0x200	/* HPI frame payload cap (from ref) */

/* link side the chip is booted as */
enum mt_mode {
	MT_MODE_CPE = 0,	/* firmware id 2 - customer end */
	MT_MODE_CO  = 1,	/* firmware id 1 - exchange end */
};

/*
 * Firmware download is a three-stage stream, matching the reference
 * download_firmware(chipid, stage, len, buf) ioctl 0x7600:
 *   stage 1 = reset + begin (len/buf ignored)
 *   stage 2 = one data chunk (<= MT_MAX_FRAME bytes)
 *   stage 3 = end + go idle
 */
struct mt_fw_chunk {
	__u8  chip;		/* chip id (1 = first/only) */
	__u8  stage;		/* 1 begin, 2 data, 3 end */
	__u16 len;		/* bytes in data[] for stage 2 */
	__u8  data[MT_MAX_FRAME];
};

struct mt_sysinfo {		/* get_system_info, ioctl 0x760a (8 bytes in ref) */
	__u8 raw[8];
};

/* MIB access: an OID is 3..4 bytes "a.b.c[.d]" packed, value up to 3 bytes. */
struct mt_mib {
	__u8  oid[4];
	__u8  oid_len;
	__u8  val[3];		/* 24-bit value, big-endian */
	__u8  is_set;		/* 1 = set, 0 = get */
};

/*
 * Raw HPI exchange (debug/bring-up): write wlen bytes, wait wait_us, read rlen
 * bytes (5 us apart, as DrayOS's probe at 0x80331e04 does).  buf holds the
 * bytes to write on entry and the bytes read on return.
 */
struct mt_raw {
	__u16 wlen;
	__u16 rlen;
	__u32 wait_us;
	__u8  buf[MT_MAX_FRAME];
};

#define MT_IOC_MAGIC		'V'
#define MT_IOC_FW_CHUNK		_IOW(MT_IOC_MAGIC, 0x00, struct mt_fw_chunk)
#define MT_IOC_INIT_CHIP	_IO(MT_IOC_MAGIC,  0x02)
#define MT_IOC_INIT_MODEM	_IO(MT_IOC_MAGIC,  0x03)
#define MT_IOC_RESET_MODEM	_IO(MT_IOC_MAGIC,  0x04)
#define MT_IOC_CONNECT		_IO(MT_IOC_MAGIC,  0x05)
#define MT_IOC_DISCONNECT	_IO(MT_IOC_MAGIC,  0x06)
#define MT_IOC_SHUTDOWN		_IO(MT_IOC_MAGIC,  0x09)
#define MT_IOC_SYSINFO		_IOR(MT_IOC_MAGIC, 0x0a, struct mt_sysinfo)
#define MT_IOC_SET_MODE		_IOW(MT_IOC_MAGIC, 0x20, int)   /* enum mt_mode */
#define MT_IOC_GET_MODE		_IOR(MT_IOC_MAGIC, 0x21, int)
#define MT_IOC_MIB		_IOWR(MT_IOC_MAGIC,0x22, struct mt_mib)
#define MT_IOC_RAW		_IOWR(MT_IOC_MAGIC,0x23, struct mt_raw)

#endif /* _METANOIA_VDSL_H */
