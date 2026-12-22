// SPDX-License-Identifier: GPL-2.0
/*
 * metanoia-ctl - load the Metanoia DSP firmware and bring the line up.
 *
 * Mirrors Planet dslcli's download_package_firmware(): the firmware package
 * (firmware_package.b) holds a table of 3-byte big-endian offsets from 0x24,
 * indexed by firmware id (CO = 1, CPE = 2), and a second "binary driver"
 * image referenced near 0x2ca.  Each image is streamed to the driver in
 * <=512-byte chunks (ioctl stages 1 begin / 2 data / 3 end).
 *
 * STATUS: UNTESTED.  Offsets are from the decompiled dslcli; the init/connect
 * control frames are not yet filled in (TODO hw).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/ioctl.h>

#include "metanoia_vdsl.h"

#define DEV "/dev/vdsl"
#define CHUNK 512

static int rd3(int fd, long off)
{
	unsigned char b[3];

	if (lseek(fd, off, SEEK_SET) < 0 || read(fd, b, 3) != 3)
		return -1;
	return (b[0] << 16) | (b[1] << 8) | b[2];
}

static int stream(int dev, int fw, int chip, long start, int len)
{
	struct mt_fw_chunk c;
	int left = len;

	memset(&c, 0, sizeof(c));
	c.chip = chip; c.stage = 1;
	if (ioctl(dev, MT_IOC_FW_CHUNK, &c) < 0) { perror("fw begin"); return -1; }

	if (lseek(fw, start, SEEK_SET) < 0) return -1;
	while (left > 0) {
		int n = left < CHUNK ? left : CHUNK;

		if (read(fw, c.data, n) != n) { perror("fw read"); return -1; }
		c.stage = 2; c.len = n;
		if (ioctl(dev, MT_IOC_FW_CHUNK, &c) < 0) { perror("fw data"); return -1; }
		left -= n;
	}
	c.stage = 3; c.len = 0;
	if (ioctl(dev, MT_IOC_FW_CHUNK, &c) < 0) { perror("fw end"); return -1; }
	return 0;
}

/* ===================================================================== *
 * DSP memory frames + MIB layer.  Ported from the GPL Planet vdsl.ko
 * (new_dsp_get/new_dsp_set/dsp_frame_exchange, get_mib2_header,
 * trans_mib_addr, spdl_body/gpdl_body, hpi_cmd_model) and verified on a
 * Vigor 2850 (DrayOS's probe "00 6c 31 00 00 00 45 71" is a get of 0x6c31).
 *
 * Frame (8 bytes, no length prefix): [port<<6 | set<<5 | mode<<3 | seq]
 * [addr hi][addr lo][d0 d1 d2][~fcs lo][~fcs hi], fcs = CRC-16/X.25 over the
 * first 6 bytes.  The reply has the same layout.  Every exchange must be
 * exactly 8 out / 8 in, or the chip's mailbox goes out of step.
 * ===================================================================== */

static int g_dev = -1;
static unsigned g_seq;

static uint16_t fcs16(const uint8_t *b, int n)
{
	uint16_t f = 0xffff;
	int i, k;

	for (i = 0; i < n; i++) {
		f ^= b[i];
		for (k = 0; k < 8; k++)
			f = (f & 1) ? (f >> 1) ^ 0x8408 : f >> 1;
	}
	return ~f;
}

/* one exchange; returns 0 and the 24-bit value, or <0 */
static int dsp_xfer(unsigned addr, int set, uint32_t val, uint32_t *out)
{
	struct mt_raw r;
	uint16_t f;
	int try;

	static int gap_us = -1;

	if (gap_us < 0) {	/* Planet's trans_delay before each frame */
		const char *e = getenv("MT_GAP_US");
		gap_us = e ? atoi(e) : 2000;
	}
	for (try = 0; try < 3; try++) {
		if (gap_us)
			usleep(gap_us);
		g_seq = (g_seq + 1 < 8) ? g_seq + 1 : 0;
		memset(&r, 0, sizeof(r));
		r.buf[0] = (set ? 0x20 : 0) | (g_seq & 7);	/* port 0, mode 0 */
		r.buf[1] = addr >> 8;
		r.buf[2] = addr;
		r.buf[3] = val >> 16;
		r.buf[4] = val >> 8;
		r.buf[5] = val;
		f = fcs16(r.buf, 6);
		r.buf[6] = f & 0xff;
		r.buf[7] = f >> 8;
		r.wlen = 8;
		r.rlen = 8;
		r.wait_us = 500;
		if (ioctl(g_dev, MT_IOC_RAW, &r) < 0) { perror("raw"); return -1; }
		f = fcs16(r.buf, 6);
		if (r.buf[6] == (f & 0xff) && r.buf[7] == (f >> 8) &&
		    r.buf[1] == ((addr >> 8) & 0xff) && r.buf[2] == (addr & 0xff)) {
			if (out)
				*out = (r.buf[3] << 16) | (r.buf[4] << 8) | r.buf[5];
			return 0;
		}
		fprintf(stderr, "dsp %s %04x: bad reply %02x %02x %02x %02x %02x %02x %02x %02x\n",
			set ? "set" : "get", addr, r.buf[0], r.buf[1], r.buf[2], r.buf[3],
			r.buf[4], r.buf[5], r.buf[6], r.buf[7]);
	}
	return -1;
}

/* ---- binary driver (MIB address map, stays on the host) ---- */

static uint32_t *bd;		/* little-endian words from the package */
static int bd_n;
static unsigned add_start[64];

static int bd_load(int fw)
{
	int start = rd3(fw, 0x2ca), len = rd3(fw, 0x2cd), i;
	uint8_t *b;

	if (start <= 0 || len < 0x200 || len > 0x10000) return -1;
	b = malloc(len);
	bd = malloc(len);
	if (!b || !bd || lseek(fw, start, SEEK_SET) < 0 || read(fw, b, len) != len)
		return -1;
	bd_n = len / 4;
	for (i = 0; i < bd_n; i++)
		bd[i] = b[4*i] | b[4*i+1] << 8 | b[4*i+2] << 16 | (uint32_t)b[4*i+3] << 24;
	free(b);
	if (bd[0] != 0x4d455441) { fprintf(stderr, "bindrv signature %08x != META\n", bd[0]); return -1; }
	return 0;
}

/* get_mib2_header: check the chip's MIB version, read the base-address table */
static int mib_header(void)
{
	uint32_t v;
	unsigned k;

	if (dsp_xfer(bd[4], 0, 0, &v)) return -1;
	if (v != (bd[3] & 0xffffff)) {
		fprintf(stderr, "MIB version: chip %06x, binary driver %06x\n", v, bd[3]);
		return -1;
	}
	if (bd[7] > 64) return -1;
	for (k = 0; k < bd[7]; k++) {
		if (dsp_xfer(bd[6] + k, 0, 0, &v)) return -1;
		add_start[k] = v & 0xffff;
	}
	return 0;
}

/* trans_mib_addr (literal port): returns word count, *addr = DSP address */
static int trans_mib_addr(int g, int t, int inst, int item, unsigned *addr)
{
	int N = bd[9], M = bd[8], k = -1, j, sub, r7, r6, r4, x, prev;
	int first = 1, i = item - 1;
	uint32_t *T = &bd[0x20];

	for (j = 0; j < N; j++)
		if ((int)(T[j] >> 29) == g && (int)((T[j] & 0x1f000000) >> 24) == t - 1) { k = j; break; }
	if (k < 0) return -1;
	sub = (T[k] & 0xf0) >> 4;
	r7 = k; r6 = k;
	if (i >= M) {
		r4 = sub ? N - sub : k;
		first = 0;
		for (;;) {
			r7 = r4;
			i -= M;
			if (i < M) break;
			r4 = r7 - 1;
			r6 = r7;
		}
	}
	x = M * r7 + N + i;
	if (x + 0x20 >= bd_n) return -1;
	if (i == 0)
		prev = first ? 0 : (int)bd[M * r6 + N + M + 0x1f];
	else
		prev = bd[x + 0x1f];
	*addr = (inst - 1) * ((T[k] & 0xffff00) >> 8) + add_start[k] + prev;
	return bd[x + 0x20] - prev;
}

static int oid_parse(const char *oid, int *g, int *t, int *item, int *inst)
{
	*inst = 1;
	return sscanf(oid, "%d.%d.%d.%d", g, t, item, inst) >= 3 ? 0 : -1;
}

/* spdl_body: hex string, 6 digits per 24-bit word */
static int mib_set(const char *oid, const char *hex)
{
	int g, t, item, inst, n, len = strlen(hex), w;
	unsigned addr;
	char buf[7];

	if (oid_parse(oid, &g, &t, &item, &inst)) return -1;
	n = trans_mib_addr(g, t, inst, item, &addr);
	if (n < 0) { fprintf(stderr, "%s: no such OID\n", oid); return -1; }
	if (len > 6 && len % 6) { fprintf(stderr, "value must be 6 hex digits per word\n"); return -1; }
	if (len > n * 6) { fprintf(stderr, "%s: value too long (%d words)\n", oid, n); return -1; }
	for (w = 0; w * 6 < (len > 6 ? len : 1); w++) {
		snprintf(buf, sizeof(buf), "%.6s", hex + w * 6);
		if (dsp_xfer(addr + w, 1, strtoul(buf, NULL, 16), NULL)) return -1;
	}
	return 0;
}

/* gpdl_body: returns the words as one hex string */
static int mib_get(const char *oid, char *out, int cap)
{
	int g, t, item, inst, n, w;
	unsigned addr;
	uint32_t v;

	if (oid_parse(oid, &g, &t, &item, &inst)) return -1;
	n = trans_mib_addr(g, t, inst, item, &addr);
	if (n <= 0) { fprintf(stderr, "%s: no such OID\n", oid); return -1; }
	out[0] = 0;
	for (w = 0; w < n && (w + 1) * 6 < cap; w++) {
		if (dsp_xfer(addr + w, 0, 0, &v)) return -1;
		sprintf(out + w * 6, "%06X", v);
	}
	return 0;
}

/* ---- band-plan profiles inside the package ----
 * Header: 0x0c = count, 0x0f = directory offset (24-bit BE).  Directory
 * entries are 0x48 bytes: list offset (24-bit), name length (24-bit), name.
 * A list is (len24, OID, len24, hex value) pairs, ending at OID "0.0.0.0".
 * These are the named sets dslcli applies with set_package_profile_by_name. */

static uint8_t *pkg_buf;
static long pkg_len;

static unsigned pu24(long o)
{
	return (o >= 0 && o + 3 <= pkg_len) ?
		(pkg_buf[o] << 16 | pkg_buf[o+1] << 8 | pkg_buf[o+2]) : 0;
}

static int pkg_read(const char *path)
{
	FILE *f = fopen(path, "rb");

	if (!f) { perror(path); return -1; }
	fseek(f, 0, SEEK_END);
	pkg_len = ftell(f);
	rewind(f);
	pkg_buf = malloc(pkg_len > 0 ? pkg_len : 1);
	if (!pkg_buf || fread(pkg_buf, 1, pkg_len, f) != (size_t)pkg_len) {
		fclose(f);
		fprintf(stderr, "%s: read failed\n", path);
		return -1;
	}
	fclose(f);
	return 0;
}

/* name of plan i into out; returns its list offset, or 0 */
static long plan_entry(unsigned i, char *out, int cap)
{
	long e = pu24(0x0f) + 0x48L * i;
	unsigned ln = pu24(e + 3);

	if (i >= pu24(0x0c) || e + 6 + ln > pkg_len || ln == 0 || ln >= (unsigned)cap || ln > 0x40)
		return 0;
	memcpy(out, pkg_buf + e + 6, ln);
	out[ln] = 0;
	return pu24(e);
}

static int plans_list(void)
{
	char name[0x48];
	unsigned i, n = pu24(0x0c);

	for (i = 0; i < n; i++)
		if (plan_entry(i, name, sizeof(name)))
			printf("%s\n", name);
	return n ? 0 : 1;
}

/* walk plan NAME; apply (chip) or print (dry) each OID/value */
static int plan_apply(const char *want, int dry)
{
	char name[0x48], oid[65], *val;
	unsigned i, n = pu24(0x0c), l;
	long o = 0;
	int rc = 0, count = 0;

	for (i = 0; i < n; i++)
		if ((o = plan_entry(i, name, sizeof(name))) && !strcmp(name, want))
			break;
	if (i == n) { fprintf(stderr, "%s: no such band plan (see: metanoia-ctl bandplans)\n", want); return 1; }

	while (o + 3 <= pkg_len) {
		l = pu24(o);
		if (l == 0 || l > 64 || o + 3 + l > pkg_len) break;
		memcpy(oid, pkg_buf + o + 3, l);
		oid[l] = 0;
		o += 3 + l;
		if (!strcmp(oid, "0.0.0.0")) break;
		l = pu24(o);
		if (o + 3 + l > pkg_len) break;
		val = malloc(l + 1);
		if (!val) return 1;
		memcpy(val, pkg_buf + o + 3, l);
		val[l] = 0;
		o += 3 + l;
		if (dry)
			printf("%s %s\n", oid, val);
		else if (mib_set(oid, val)) {
			fprintf(stderr, "%s: set failed\n", oid);
			rc = 1;
		}
		free(val);
		count++;
	}
	if (!dry)
		fprintf(stderr, "%s: %d MIBs%s\n", want, count, rc ? ", some failed" : "");
	return count ? rc : 1;
}

/* hpi_cmd_model: wait for 2.1.8 == 0, set 2.1.7 = code, then 2.1.8 = 1.
 * Codes (DrayOS 0x8032bdc0 callers): "3" connect, "4" disconnect,
 * "0" reset/init/shutdown; 0x1a clears the modem error buffer. */
static int cmd_model(const char *code)
{
	char v[64];
	int i;

	for (i = 0; i < 100; i++) {
		if (mib_get("2.1.8", v, sizeof(v))) return -1;
		if (strtoul(v, NULL, 16) == 0) break;
		usleep(20000);
	}
	if (i == 100) { fprintf(stderr, "host command busy\n"); return -1; }
	if (mib_set("2.1.7", code)) return -1;
	return mib_set("2.1.8", "1");
}

static int mib_main(int argc, char **argv)
{
	const char *pkg = getenv("MT_PACKAGE");
	char v[1024];
	int fw;

	if (!pkg) pkg = "/lib/firmware/metanoia/firmware_package.b";

	/* band plans: read from the package; listing needs no chip */
	if (!strcmp(argv[1], "bandplans"))
		return pkg_read(pkg) ? 1 : plans_list();
	if (!strcmp(argv[1], "bandplan") && argc > 3 && !strcmp(argv[3], "-n"))
		return pkg_read(pkg) ? 1 : plan_apply(argv[2], 1);

	g_dev = open(DEV, O_RDWR);
	if (g_dev < 0) { perror(DEV); return 1; }
	fw = open(pkg, O_RDONLY);
	if (fw < 0 || bd_load(fw)) { fprintf(stderr, "%s: cannot load binary driver\n", pkg); return 1; }
	if (mib_header()) { fprintf(stderr, "MIB header failed (firmware loaded?)\n"); return 1; }

	if (!strcmp(argv[1], "get") && argc > 2) {
		int a, rc = 0;

		/* several OIDs per call: the MIB header is read only once */
		for (a = 2; a < argc; a++) {
			if (mib_get(argv[a], v, sizeof(v))) { rc = 1; continue; }
			printf("%s %s\n", argv[a], v);
		}
		return rc;
	} else if (!strcmp(argv[1], "set") && argc > 3) {
		if (mib_set(argv[2], argv[3])) return 1;
		printf("%s set\n", argv[2]);
	} else if (!strcmp(argv[1], "connect")) {
		return cmd_model("3") ? 1 : 0;
	} else if (!strcmp(argv[1], "disconnect")) {
		return cmd_model("4") ? 1 : 0;
	} else if (!strcmp(argv[1], "cmd") && argc > 2) {
		return cmd_model(argv[2]) ? 1 : 0;
	} else if (!strcmp(argv[1], "bandplan") && argc > 2) {
		return pkg_read(pkg) ? 1 : plan_apply(argv[2], 0);
	} else {
		fprintf(stderr, "usage: metanoia-ctl get OID | set OID HEX | connect | disconnect | cmd CODE\n"
			"       (binary driver from $MT_PACKAGE, default %s)\n", pkg);
		return 2;
	}
	return 0;
}

static int usage(void)
{
	fprintf(stderr,
		"usage: metanoia-ctl co|cpe [PACKAGE]   load the DSP firmware (drops the line)\n"
		"       metanoia-ctl get OID...         read MIBs\n"
		"       metanoia-ctl set OID HEX        write a MIB\n"
		"       metanoia-ctl connect | disconnect | cmd CODE\n"
		"       metanoia-ctl bandplans           list the package's band-plan sets\n"
		"       metanoia-ctl bandplan NAME [-n]  apply one (-n: print, no chip)\n"
		"       metanoia-ctl raw RLEN WAIT_US [HEXBYTE...]\n"
		"MIB commands use the binary driver from $MT_PACKAGE (default\n"
		"/lib/firmware/metanoia/firmware_package.b).  Line status: /tmp/vdsl.status\n");
	return 2;
}

int main(int argc, char **argv)
{
	/* no default mode: loading firmware must be asked for explicitly */
	const char *mode;

	if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") ||
	    !strcmp(argv[1], "help"))
		return usage();
	mode = argv[1];
	const char *fwpath = argc > 2 ? argv[2] :
		"/lib/firmware/metanoia/firmware_package.b";
	int id, dev, fw, start, next, len, mv;
	off_t fwlen;

	if (argc > 1 && (!strcmp(mode, "get") || !strcmp(mode, "set") ||
			 !strcmp(mode, "connect") || !strcmp(mode, "disconnect") ||
			 !strcmp(mode, "cmd") || !strcmp(mode, "bandplans") ||
			 !strcmp(mode, "bandplan")))
		return mib_main(argc, argv);
	if (!strcmp(mode, "raw")) {	/* raw <rlen> <wait_us> <hex bytes...> */
		struct mt_raw r;
		int i;

		if (argc < 4) { fprintf(stderr, "usage: %s raw rlen wait_us [hexbyte...]\n", argv[0]); return 2; }
		memset(&r, 0, sizeof(r));
		r.rlen = atoi(argv[2]);
		r.wait_us = atoi(argv[3]);
		for (i = 4; i < argc && r.wlen < MT_MAX_FRAME; i++)
			r.buf[r.wlen++] = strtoul(argv[i], NULL, 16);
		dev = open(DEV, O_RDWR);
		if (dev < 0) { perror(DEV); return 1; }
		if (ioctl(dev, MT_IOC_RAW, &r) < 0) { perror("raw"); return 1; }
		printf("rx:");
		for (i = 0; i < r.rlen; i++)
			printf(" %02x", r.buf[i]);
		printf("\n");
		return 0;
	}
	if (!strcmp(mode, "co"))  { id = 1; mv = MT_MODE_CO; }
	else if (!strcmp(mode, "cpe")) { id = 2; mv = MT_MODE_CPE; }
	else return usage();

	dev = open(DEV, O_RDWR);
	if (dev < 0) { perror(DEV); return 1; }
	fw = open(fwpath, O_RDONLY);
	if (fw < 0) { perror(fwpath); return 1; }
	fwlen = lseek(fw, 0, SEEK_END);
	if (fwlen < 0x300) { fprintf(stderr, "%s: too short\n", fwpath); return 1; }

	if (ioctl(dev, MT_IOC_SET_MODE, &mv) < 0)
		perror("set mode (continuing)");

	/* main DSP image: table entry id -> start, id+1 -> end */
	start = rd3(fw, 0x24 + id * 3);
	next  = rd3(fw, 0x24 + (id + 1) * 3);
	if (start < 0 || next < 0 || next <= start || next > fwlen) {
		fprintf(stderr, "bad package table (start=%d next=%d)\n", start, next);
		return 1;
	}
	len = next - start;
	printf("metanoia-ctl: %s image id %d @ %#x len %d\n", mode, id, start, len);
	if (stream(dev, fw, 1, start, len) < 0) return 1;

	/* "binary driver" image (second stage): 0x2ca = start, 0x2cd = LENGTH
	 * (not an end offset).  Confirmed against DrayOS 3.8.8.2, which logs
	 * "VDSL Driver Size: 10528 bytes start is 55008" for 0xd6e0 / 0x2920. */
	start = rd3(fw, 0x2ca);
	len   = rd3(fw, 0x2cd);
	/* NOT streamed raw: DrayOS (0x8032eaa8) only buffers it in stage 2 and
	 * sends it via the frame protocol in stage 3.  Until that is ported,
	 * report and skip (sending it through FW_CHUNK would reset the chip). */
	printf("metanoia-ctl: bindrv @ %#x len %d (host-side MIB map; used by get/set)\n",
	       start, len);
	if (0) {
		printf("metanoia-ctl: bindrv @ %#x len %d\n", start, len);
		if (stream(dev, fw, 1, start, len) < 0) return 1;
	}

	/* TODO(hw): MT_IOC_INIT_CHIP / INIT_MODEM / CONNECT once the exact
	 * control frames are confirmed on a board. */
	printf("metanoia-ctl: firmware loaded (%s). init/connect: TODO(hw).\n", mode);
	return 0;
}
