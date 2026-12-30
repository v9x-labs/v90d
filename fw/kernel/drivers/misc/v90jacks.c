// SPDX-License-Identifier: GPL-2.0
/*
 * The two network jacks of the Grandstream HT812, for the v90d project.
 *
 * The Ethernet controller has a fixed link to a switch chip, so its own link
 * says nothing about the jacks. Each jack has a PHY inside the switch, which
 * answers on the controller's MDIO bus like any other. The files
 * /sys/devices/platform/jacks/lan and wan give the state of one jack:
 *
 *   "1000 full", "100 half", ...	a link, its speed (Mbit/s, 0 = not known)
 *   "down"				no link
 *   "unknown"				not a switch this driver knows
 *
 * A PHY is asked only when a file is read, and nothing is ever written to it.
 * The switch's own registers are left alone: reading them needs a write that
 * selects a page.
 *
 * The Ethernet driver does not use the MDIO bus of a controller with a fixed
 * link, so its two registers are used here directly. The driver finds the
 * board by its name, not by a node of its own in the device tree: the tree of
 * the HT812 comes from the loader, which an upgrade does not replace.
 */
#include <linux/err.h>
#include <linux/init.h>
#include <linux/iopoll.h>
#include <linux/mii.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>

/* the controller's MDIO registers */
#define MII_ADDR	0x10		/* [15:11] PHY, [10:6] register, [5:2] clock, [1] write, [0] busy */
#define MII_DATA	0x14
#define MII_CLOCK	(4 << 2)	/* bus clock = 200 MHz / 102 */
#define MII_BUSY	BIT(0)

#define JACK_LAN	1		/* MDIO address of the LAN jack's PHY on both switches */
#define ID_MAKER	0xfffffc00	/* the maker's part of a PHY ID */

/* The HT812 has one switch of each of two makers. */
static const struct { u32 maker; int wan; } switches[] = {
	{ 0x004dd000, 2 },	/* Qualcomm Atheros: QCA8334 */
	{ 0x001cc800, 3 },	/* Realtek: RTL8363NB */
};

static void __iomem *mac;
static DEFINE_MUTEX(lock);
static int jack_wan;		/* MDIO address of the WAN jack's PHY, 0 = switch not known */

/* a PHY's register, or below 0 */
static int phy_get(int addr, int reg)
{
	u32 v;

	if (readl_poll_timeout(mac + MII_ADDR, v, !(v & MII_BUSY), 10, 1000))
		return -EBUSY;
	writel(addr << 11 | reg << 6 | MII_CLOCK | MII_BUSY, mac + MII_ADDR);
	if (readl_poll_timeout(mac + MII_ADDR, v, !(v & MII_BUSY), 10, 1000))
		return -EBUSY;
	return readl(mac + MII_DATA) & 0xffff;
}

/* a PHY's ID, 0 when it cannot be read */
static u32 phy_id_at(int addr)
{
	int hi = phy_get(addr, MII_PHYSID1), lo = phy_get(addr, MII_PHYSID2);

	return hi < 0 || lo < 0 ? 0 : (u32)hi << 16 | lo;
}

static void find_switch(struct device *dev)
{
	u32 id = phy_id_at(JACK_LAN);
	int i;

	for (i = 0; i < ARRAY_SIZE(switches); i++)
		if ((id & ID_MAKER) == switches[i].maker && phy_id_at(switches[i].wan) == id)
			jack_wan = switches[i].wan;
	if (jack_wan)
		dev_info(dev, "PHY ID %08x, LAN at address %d, WAN at %d\n", id, JACK_LAN, jack_wan);
	else
		dev_info_once(dev, "PHY ID %08x is not one of a known switch\n", id);
}

/* the speed in Mbit/s of a PHY with a link, 0 = not known, or below 0 */
static int phy_speed(int addr, int bmsr, bool *full)
{
	int bmcr = phy_get(addr, MII_BMCR), adv, lpa, ctrl = 0, stat = 0;

	if (bmcr < 0)
		return bmcr;
	if (!(bmcr & BMCR_ANENABLE)) {
		*full = bmcr & BMCR_FULLDPLX;
		return bmcr & BMCR_SPEED1000 ? 1000 : bmcr & BMCR_SPEED100 ? 100 : 10;
	}
	adv = phy_get(addr, MII_ADVERTISE);
	lpa = phy_get(addr, MII_LPA);
	if (bmsr & BMSR_ESTATEN) {
		ctrl = phy_get(addr, MII_CTRL1000);
		stat = phy_get(addr, MII_STAT1000);
	}
	if (adv < 0 || lpa < 0 || ctrl < 0 || stat < 0)
		return -EBUSY;
	/* what both ends offer; the partner's 1000 Mbit/s bits are two places higher */
	ctrl &= stat >> 2;
	adv &= lpa;
	if (ctrl & (ADVERTISE_1000FULL | ADVERTISE_1000HALF)) {
		*full = ctrl & ADVERTISE_1000FULL;
		return 1000;
	}
	if (adv & (LPA_100FULL | LPA_100HALF)) {
		*full = adv & LPA_100FULL;
		return 100;
	}
	*full = adv & LPA_10FULL;
	return adv & (LPA_10FULL | LPA_10HALF) ? 10 : 0;
}

static ssize_t jack_show(struct device *dev, char *buf, bool wan)
{
	int addr, bmsr = -ENODEV, speed = 0;
	bool full = false;

	mutex_lock(&lock);
	if (!jack_wan)
		find_switch(dev);
	if (jack_wan) {
		addr = wan ? jack_wan : JACK_LAN;
		/* the link bit stays 0 after a loss of the link until it has been read */
		bmsr = phy_get(addr, MII_BMSR);
		if (bmsr >= 0 && !(bmsr & BMSR_LSTATUS))
			bmsr = phy_get(addr, MII_BMSR);
		if (bmsr >= 0 && (bmsr & BMSR_LSTATUS))
			speed = phy_speed(addr, bmsr, &full);
	}
	mutex_unlock(&lock);
	if (bmsr < 0 || speed < 0)
		return sysfs_emit(buf, "unknown\n");
	if (!(bmsr & BMSR_LSTATUS))
		return sysfs_emit(buf, "down\n");
	return sysfs_emit(buf, "%d %s\n", speed, full ? "full" : "half");
}

static ssize_t lan_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return jack_show(dev, buf, false);
}
static DEVICE_ATTR_RO(lan);

static ssize_t wan_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return jack_show(dev, buf, true);
}
static DEVICE_ATTR_RO(wan);

static struct attribute *jacks_attrs[] = { &dev_attr_lan.attr, &dev_attr_wan.attr, NULL };
ATTRIBUTE_GROUPS(jacks);

static int __init jacks_init(void)
{
	const struct platform_device_info info = { .name = "jacks", .id = PLATFORM_DEVID_NONE };
	struct platform_device *pdev;
	struct device_node *np;
	int ret;

	if (!of_machine_is_compatible("grandstream,ht812"))
		return 0;
	np = of_find_compatible_node(NULL, NULL, "snps,dwmac");
	mac = np ? of_iomap(np, 0) : NULL;
	of_node_put(np);
	if (!mac)
		return -ENODEV;
	pdev = platform_device_register_full(&info);
	if (IS_ERR(pdev)) {
		iounmap(mac);
		return PTR_ERR(pdev);
	}
	ret = device_add_groups(&pdev->dev, jacks_groups);
	if (ret) {
		platform_device_unregister(pdev);
		iounmap(mac);
	}
	return ret;
}
device_initcall(jacks_init);
