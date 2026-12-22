// SPDX-License-Identifier: GPL-2.0
/*
 * Metanoia MT2301 (DMT) + MT3301 (AFE) VDSL2 driver.
 *
 * The chip hangs off the SoC local bus (EBU) as a single 8-bit "host port
 * interface" (HPI) register, plus ready / irq / reset GPIOs.  The host streams
 * length-prefixed HDLC frames in and out of that one byte, downloads the DSP
 * firmware the same way, then pushes MIB parameters and connects.  CO vs CPE is
 * purely which DSP image is downloaded (CO = firmware id 1, CPE = id 2); the
 * line direction is otherwise identical to the host.
 *
 * Ported from the GPL Metanoia driver in Planet VC-230N firmware (vdsl.ko,
 * "license=GPL", author "Ian") and cross-checked against DrayTek Vigor 2850
 * DrayOS, both by decompilation (cisco-project/vigor2850/).
 *
 * STATUS: UNTESTED, no hardware.  Delays, GPIO polarity, EBU timing and the
 * exact bus address are best-effort from the reference and must be validated on
 * a board.  Items that need a real 2850 are marked TODO(hw).
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/miscdevice.h>
#include <linux/platform_device.h>
#include <linux/gpio/consumer.h>
#include <linux/of.h>

#include "metanoia_vdsl.h"

#define DRV "metanoia-vdsl"

/* Busy-loop delays between HPI byte accesses.  The reference driver spins a
 * configurable count (w_delay/r_delay/hdr_delay); exposed here as ns so they
 * can be tuned per board.  TODO(hw): measure the real timing. */
/* DrayOS streams the DSP image with a 1000-iteration busy loop (~6 us at
 * 333 MHz) after each byte (0x803349d8). */
static unsigned int w_delay_ns = 6000, r_delay_ns = 5000, hdr_delay_ns = 8000;
module_param(w_delay_ns, uint, 0644);
module_param(r_delay_ns, uint, 0644);
module_param(hdr_delay_ns, uint, 0644);

static int default_mode = MT_MODE_CPE;
module_param(default_mode, int, 0444);
MODULE_PARM_DESC(default_mode, "0=CPE, 1=CO");

struct mt_dev {
	struct device		*dev;
	void __iomem		*hpi;		/* the single 8-bit HPI register */
	bool			hpi16;		/* 16-bit bus, byte duplicated (Vigor 2850) */
	void __iomem		*latch;		/* optional write-only board latch (CPLD) */
	u16			latch_val;	/* shadow of the latch */
	u16			latch_reset;	/* latch bit(s) = chip reset, active low */
	struct gpio_desc	*gpio_rdy;	/* response-ready, input */
	struct gpio_desc	*gpio_irq;	/* host->chip attention, output */
	struct gpio_desc	*gpio_reset;	/* chip reset, output */
	struct miscdevice	misc;
	struct mutex		lock;
	enum mt_mode		mode;
	u8			rxbuf[MT_MAX_FRAME + 8];
};

/* ---- low level HPI ---- */

/*
 * Vigor 2850 (from DrayOS write_hpi_8/read_hpi_8 @0x8033421c/0x8033425c): the
 * port sits behind the CPLD on a 16-bit EBU chip-select; writes put the byte on
 * both halves (sh v|v<<8), reads take the low byte of a halfword.  Raw
 * accessors: the duplicated value is endian-neutral and DrayOS reads natively.
 */
static inline void hpi_w(struct mt_dev *m, u8 v)
{
	if (m->hpi16)
		__raw_writew(v | (v << 8), m->hpi);
	else
		writeb(v, m->hpi);
	ndelay(w_delay_ns);
}

static inline u8 hpi_r(struct mt_dev *m)
{
	u8 v = m->hpi16 ? (__raw_readw(m->hpi) & 0xff) : readb(m->hpi);

	ndelay(r_delay_ns);
	return v;
}

static void mt_latch_write(struct mt_dev *m, u16 v)
{
	m->latch_val = v;
	__raw_writew(v, m->latch);
	wmb();
}

static void mt_trigger_irq(struct mt_dev *m)
{
	/* reference pulses the host->chip attention line before a frame */
	if (m->gpio_irq) {
		gpiod_set_value(m->gpio_irq, 1);
		ndelay(hdr_delay_ns);
		gpiod_set_value(m->gpio_irq, 0);
	}
}

static void mt_reset(struct mt_dev *m)
{
	if (m->latch && m->latch_reset) {
		/* DrayOS "VDSL HW Reset" (0x802cab44): latch bit low, ~110 ms,
		 * high, ~110 ms */
		mt_latch_write(m, m->latch_val & ~m->latch_reset);
		msleep(110);
		mt_latch_write(m, m->latch_val | m->latch_reset);
		msleep(110);
		return;
	}
	if (!m->gpio_reset)
		return;
	gpiod_set_value(m->gpio_reset, 1);	/* assert */
	msleep(5);
	gpiod_set_value(m->gpio_reset, 0);	/* release */
	msleep(50);
}

/* ---- HDLC framing / FCS (CRC-16/X.25) ---- */

static u16 fcs_update(u8 b, u16 fcs)
{
	int i;

	fcs ^= b;
	for (i = 0; i < 8; i++)
		fcs = (fcs & 1) ? (fcs >> 1) ^ 0x8408 : (fcs >> 1);
	return fcs;
}

/* build an HDLC frame (0x7e flags, 0x7d/0x5e-0x5d escaping, trailing FCS)
 * into @out; returns length, or -E on overflow. */
static int mt_hdlc_build(u8 *out, int cap, const u8 *pay, int n)
{
	u16 fcs = 0xffff;
	int o = 0, i;

	#define PUT(c) do { if (o >= cap) return -ENOSPC; out[o++] = (c); } while (0)
	#define PUT_ESC(c) do { \
		if ((c) == 0x7e || (c) == 0x7d) { PUT(0x7d); PUT((c) ^ 0x20); } \
		else PUT(c); } while (0)

	PUT(0x7e);
	for (i = 0; i < n; i++) {
		fcs = fcs_update(pay[i], fcs);
		PUT_ESC(pay[i]);
	}
	fcs = ~fcs;
	PUT_ESC(fcs & 0xff);
	PUT_ESC((fcs >> 8) & 0xff);
	PUT(0x7e);
	return o;
	#undef PUT
	#undef PUT_ESC
}

/*
 * Exchange one frame: write a 2-byte big-endian length then the (framed)
 * payload byte-by-byte through the HPI, then read the reply the same way
 * (2-byte length + bytes) into m->rxbuf.  Returns rx length or -E.
 * TODO(hw): the reference polls gpio_rdy / a status byte before reading; here
 * we read straight back after hdr_delay.  Add rdy polling once measured.
 */
static int mt_xfer(struct mt_dev *m, const u8 *frame, int flen)
{
	int i, n;
	u16 total = flen + 2;	/* reference prefixes length+2 */

	if (total > MT_MAX_FRAME)
		return -EMSGSIZE;

	mt_trigger_irq(m);
	hpi_w(m, (total >> 8) & 0xff);
	hpi_w(m, total & 0xff);
	hpi_w(m, frame[0]);
	ndelay(hdr_delay_ns);
	for (i = 1; i < flen; i++)
		hpi_w(m, frame[i]);

	/* read reply length */
	n = (hpi_r(m) << 8);
	n |= hpi_r(m);
	if (n < 2 || n > MT_MAX_FRAME)
		return -EIO;
	for (i = 0; i < n - 2 && i < (int)sizeof(m->rxbuf); i++)
		m->rxbuf[i] = hpi_r(m);
	return i;
}

/* ---- firmware download (raw byte stream, no framing) ---- */

static int mt_fw_stage(struct mt_dev *m, const struct mt_fw_chunk *c)
{
	int i;

	switch (c->stage) {
	case 1:				/* begin: reset, go to download */
		mt_reset(m);
		msleep(500);		/* DrayOS 0x8032ea48: 0x1f3 x 1 ms */
		return 0;
	case 2:				/* data: stream bytes */
		for (i = 0; i < c->len; i++)
			hpi_w(m, c->data[i]);
		return 0;
	case 3:				/* end: settle (DrayOS: 0x63 x 1 ms) */
		msleep(100);
		return 0;
	default:
		return -EINVAL;
	}
}

/* ---- char device ---- */

static long mt_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct mt_dev *m = container_of(f->private_data, struct mt_dev, misc);
	void __user *up = (void __user *)arg;
	int ret = 0, v;

	mutex_lock(&m->lock);
	switch (cmd) {
	case MT_IOC_FW_CHUNK: {
		struct mt_fw_chunk *c = kmalloc(sizeof(*c), GFP_KERNEL);

		if (!c) { ret = -ENOMEM; break; }
		if (copy_from_user(c, up, sizeof(*c))) ret = -EFAULT;
		else if (c->len > MT_MAX_FRAME) ret = -EINVAL;
		else ret = mt_fw_stage(m, c);
		kfree(c);
		break;
	}
	case MT_IOC_RAW: {
		struct mt_raw *r = kmalloc(sizeof(*r), GFP_KERNEL);
		int i;

		if (!r) { ret = -ENOMEM; break; }
		if (copy_from_user(r, up, sizeof(*r))) { ret = -EFAULT; kfree(r); break; }
		if (r->wlen > MT_MAX_FRAME || r->rlen > MT_MAX_FRAME ||
		    r->wait_us > 1000000) { ret = -EINVAL; kfree(r); break; }
		for (i = 0; i < r->wlen; i++)
			hpi_w(m, r->buf[i]);
		if (r->wait_us)
			usleep_range(r->wait_us, r->wait_us + 100);
		for (i = 0; i < r->rlen; i++)
			r->buf[i] = hpi_r(m);
		if (copy_to_user(up, r, sizeof(*r)))
			ret = -EFAULT;
		kfree(r);
		break;
	}
	case MT_IOC_RESET_MODEM:
		mt_reset(m);
		break;
	case MT_IOC_SET_MODE:
		if (copy_from_user(&v, up, sizeof(v))) { ret = -EFAULT; break; }
		if (v != MT_MODE_CO && v != MT_MODE_CPE) { ret = -EINVAL; break; }
		m->mode = v;
		break;
	case MT_IOC_GET_MODE:
		v = m->mode;
		if (copy_to_user(up, &v, sizeof(v))) ret = -EFAULT;
		break;
	case MT_IOC_INIT_CHIP:
	case MT_IOC_INIT_MODEM:
	case MT_IOC_CONNECT:
	case MT_IOC_DISCONNECT:
	case MT_IOC_SHUTDOWN:
		/* These map to short canned control frames in the reference.
		 * TODO(hw): fill the exact frame bytes from dslcli co.scr/cpe.scr
		 * once validated; left as no-ops that report success-of-xfer. */
		ret = -EOPNOTSUPP;
		break;
	case MT_IOC_MIB: {
		struct mt_mib mib;
		u8 pay[10], frame[MT_MAX_FRAME];
		int fl;

		if (copy_from_user(&mib, up, sizeof(mib))) { ret = -EFAULT; break; }
		/* reference MIB-set frame: 0x12 0x12 <oid nibbles...> <24-bit val> */
		pay[0] = 0x12; pay[1] = 0x12;
		memcpy(&pay[2], mib.oid, 4);
		pay[6] = mib.is_set ? 1 : 0;
		pay[7] = mib.val[0]; pay[8] = mib.val[1]; pay[9] = mib.val[2];
		fl = mt_hdlc_build(frame, sizeof(frame), pay, sizeof(pay));
		if (fl < 0) { ret = fl; break; }
		ret = mt_xfer(m, frame, fl);
		if (ret >= 0 && !mib.is_set) {
			memcpy(mib.val, &m->rxbuf[7], 3);	/* TODO(hw): offset */
			if (copy_to_user(up, &mib, sizeof(mib))) ret = -EFAULT;
			else ret = 0;
		} else if (ret >= 0) {
			ret = 0;
		}
		break;
	}
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&m->lock);
	return ret;
}

static const struct file_operations mt_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= mt_ioctl,
	.llseek		= no_llseek,
};

/* ---- sysfs: mode ---- */

static ssize_t mode_show(struct device *d, struct device_attribute *a, char *buf)
{
	struct mt_dev *m = dev_get_drvdata(d);

	return sysfs_emit(buf, "%s\n", m->mode == MT_MODE_CO ? "co" : "cpe");
}

static ssize_t mode_store(struct device *d, struct device_attribute *a,
			  const char *buf, size_t n)
{
	struct mt_dev *m = dev_get_drvdata(d);

	if (sysfs_streq(buf, "co"))	m->mode = MT_MODE_CO;
	else if (sysfs_streq(buf, "cpe"))	m->mode = MT_MODE_CPE;
	else return -EINVAL;
	return n;
}
static DEVICE_ATTR_RW(mode);

/* ---- probe ---- */

static int mt_probe(struct platform_device *pdev)
{
	struct device_node *np = pdev->dev.of_node;
	struct mt_dev *m;
	u32 buscon[2];
	int ret;

	m = devm_kzalloc(&pdev->dev, sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;
	m->dev = &pdev->dev;
	mutex_init(&m->lock);
	m->mode = default_mode ? MT_MODE_CO : MT_MODE_CPE;

	m->hpi = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(m->hpi))
		return dev_err_probe(&pdev->dev, PTR_ERR(m->hpi), "map HPI\n");
	m->hpi16 = of_property_read_bool(np, "metanoia,hpi-16bit");

	/*
	 * Optional EBU chip-select timing for the bus the HPI sits on.  On the
	 * Vigor 2850 DrayOS IO_Port_Init (0x802c9dfc) sets BUSCON0 = 0x8001d7ff
	 * (U-Boot leaves 0x8001d195); bit 31 (write disable) must stay clear for
	 * HPI/latch writes.  Given as <phys-addr value>.
	 */
	if (!of_property_read_u32_array(np, "lantiq,ebu-buscon", buscon, 2)) {
		void __iomem *b = ioremap(buscon[0], 4);

		if (!b)
			return -ENOMEM;
		dev_info(&pdev->dev, "EBU BUSCON @%08x: %08x -> %08x\n",
			 buscon[0], __raw_readl(b), buscon[1]);
		__raw_writel(buscon[1], b);
		iounmap(b);
	}

	/* Optional write-only board latch (Vigor 2850 CPLD at CS0+0x800000):
	 * reg index 1, initial value, and which bit resets the chip. */
	if (platform_get_resource(pdev, IORESOURCE_MEM, 1)) {
		u32 v = 0;

		m->latch = devm_platform_ioremap_resource(pdev, 1);
		if (IS_ERR(m->latch))
			return dev_err_probe(&pdev->dev, PTR_ERR(m->latch), "map latch\n");
		of_property_read_u32(np, "metanoia,latch-reset-mask", &v);
		m->latch_reset = v;
		v = 0;
		if (!of_property_read_u32(np, "metanoia,latch-init", &v))
			mt_latch_write(m, v);
		else
			m->latch_val = 0;
	}

	/* GPIOs: rdy (in), irq (out), reset (out).  Optional until we know the
	 * 2850 wiring; names come from the DT node. */
	m->gpio_rdy = devm_gpiod_get_optional(&pdev->dev, "rdy", GPIOD_IN);
	m->gpio_irq = devm_gpiod_get_optional(&pdev->dev, "irq", GPIOD_OUT_LOW);
	m->gpio_reset = devm_gpiod_get_optional(&pdev->dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(m->gpio_rdy) || IS_ERR(m->gpio_irq) || IS_ERR(m->gpio_reset))
		return dev_err_probe(&pdev->dev, -EINVAL, "gpios\n");

	m->misc.minor = MISC_DYNAMIC_MINOR;
	m->misc.name = "vdsl";
	m->misc.fops = &mt_fops;
	ret = misc_register(&m->misc);
	if (ret)
		return ret;

	platform_set_drvdata(pdev, m);
	device_create_file(&pdev->dev, &dev_attr_mode);
	dev_info(&pdev->dev, "Metanoia VDSL at %pr (%s HPI%s), default %s\n",
		 platform_get_resource(pdev, IORESOURCE_MEM, 0),
		 m->hpi16 ? "16-bit" : "8-bit",
		 m->latch ? ", CPLD latch reset" : "",
		 m->mode == MT_MODE_CO ? "CO" : "CPE");
	return 0;
}

static int mt_remove(struct platform_device *pdev)
{
	struct mt_dev *m = platform_get_drvdata(pdev);

	device_remove_file(&pdev->dev, &dev_attr_mode);
	misc_deregister(&m->misc);
	return 0;
}

static const struct of_device_id mt_of[] = {
	{ .compatible = "metanoia,mt2301" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt_of);

static struct platform_driver mt_driver = {
	.probe	= mt_probe,
	.remove	= mt_remove,
	.driver	= {
		.name		= DRV,
		.of_match_table	= mt_of,
	},
};
module_platform_driver(mt_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Metanoia MT2301/MT3301 VDSL2 (CO/CPE) - untested");
MODULE_AUTHOR("Derived from Planet/Metanoia GPL vdsl.ko");
