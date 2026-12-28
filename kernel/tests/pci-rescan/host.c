// SPDX-License-Identifier: GPL-2.0
/*
 * A PCI host bridge in software: a Root Port, and an endpoint with a 1 MiB BAR below it that has no power at first.
 * pci_host_probe() runs in the module's init. As with a power control driver, a work item turns the endpoint on 1 s
 * later and rescans the bus under the rescan lock. "PCITEST" lines tell run.sh how it ended.
 */
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>
#include <asm/pci.h>

static u8 rp[256], ep[256];
static bool powered, failscan;
module_param(failscan, bool, 0444);	/* only see that a failed scan drops the lock */
static struct pci_host_bridge *bridge;
static struct pci_sysdata sd = { .domain = 0x7e57, .node = NUMA_NO_NODE };
static struct resource mem = { .name = "test mem", .start = 0xc0300000, .end = 0xc3ffffff, .flags = IORESOURCE_MEM };
static struct resource io = { .name = "test io", .start = 0x8000, .end = 0x8fff, .flags = IORESOURCE_IO };
static struct resource busn = { .name = "test bus", .start = 0, .end = 0xff, .flags = IORESOURCE_BUS };

static u8 *cfg(struct pci_bus *bus, unsigned int devfn)
{
	if (devfn)
		return NULL;
	if (bus->number == 0)
		return rp;
	return bus->number == rp[PCI_SECONDARY_BUS] && powered ? ep : NULL;
}

static int rd(struct pci_bus *bus, unsigned int devfn, int where, int size, u32 *val)
{
	u8 *c = cfg(bus, devfn);

	*val = ~0;
	if (!c)
		return PCIBIOS_DEVICE_NOT_FOUND;
	*val = 0;
	if (where + size <= 256)
		memcpy(val, c + where, size);
	return 0;
}

static int wr(struct pci_bus *bus, unsigned int devfn, int where, int size, u32 val)
{
	u8 *c = cfg(bus, devfn);

	if (!c)
		return PCIBIOS_DEVICE_NOT_FOUND;
	if (where + size > 256 || (where < PCI_CACHE_LINE_SIZE && where != PCI_COMMAND))
		return 0;
	/* The address bits below a BAR's size and its type read as fixed */
	if (where >= PCI_BASE_ADDRESS_0 && where < (c == rp ? PCI_PRIMARY_BUS : PCI_CARDBUS_CIS)) {
		if (c == rp)
			val = where == PCI_BASE_ADDRESS_0 ? val & ~0xfffU : 0;
		else if (where == PCI_BASE_ADDRESS_0)
			val = (val & ~0xfffffU) | PCI_BASE_ADDRESS_MEM_TYPE_64;
		else if (where > PCI_BASE_ADDRESS_1)
			val = 0;
	}
	if (c == rp && where == PCI_IO_BASE)
		val &= size == 2 ? 0xf0f0 : 0xf0;
	/* No option ROM */
	if (where == (c == rp ? PCI_ROM_ADDRESS1 : PCI_ROM_ADDRESS))
		return 0;
	memcpy(c + where, &val, size);
	return 0;
}

static struct pci_ops ops = { .read = rd, .write = wr };

static void init_cfg(u8 *c, u16 dev, u16 class, u8 hdr, u8 type)
{
	*(u16 *)(c + PCI_VENDOR_ID) = 0x17cb;
	*(u16 *)(c + PCI_DEVICE_ID) = dev;
	*(u16 *)(c + PCI_CLASS_DEVICE) = class;
	*(u16 *)(c + PCI_STATUS) = PCI_STATUS_CAP_LIST;
	c[PCI_HEADER_TYPE] = hdr;
	c[PCI_CAPABILITY_LIST] = 0x40;
	c[0x40] = PCI_CAP_ID_EXP;
	*(u16 *)(c + 0x42) = 2 | type << 4;		/* PCIe capability version 2 */
}

static void power_on(struct work_struct *work)
{
	msleep(1000);
	pci_lock_rescan_remove();
	powered = true;
	pr_info("PCITEST rescan\n");
	pci_rescan_bus(bridge->bus);
	pci_unlock_rescan_remove();
}
static DECLARE_WORK(work, power_on);

static int __init host_init(void)
{
	struct platform_device *pdev = platform_device_register_simple("pcitest", -1, NULL, 0);
	struct pci_dev *dev;
	int ret;

	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	init_cfg(rp, 0x010b, PCI_CLASS_BRIDGE_PCI, PCI_HEADER_TYPE_BRIDGE, PCI_EXP_TYPE_ROOT_PORT);
	init_cfg(ep, 0x1101, 0xff00, PCI_HEADER_TYPE_NORMAL, PCI_EXP_TYPE_ENDPOINT);
	ep[PCI_BASE_ADDRESS_0] = PCI_BASE_ADDRESS_MEM_TYPE_64;
	bridge = pci_alloc_host_bridge(0);
	if (!bridge)
		return -ENOMEM;
	bridge->dev.parent = &pdev->dev;
	bridge->sysdata = &sd;
	bridge->ops = &ops;
	pci_add_resource(&bridge->windows, &mem);
	pci_add_resource(&bridge->windows, &io);
	pci_add_resource(&bridge->windows, &busn);
	if (failscan) {
		/* A second bridge with a taken domain and bus: the scan fails, and the lock must be free after it */
		struct pci_host_bridge *b2 = pci_alloc_host_bridge(0);

		if (!b2)
			return -ENOMEM;
		pci_host_probe(bridge);
		b2->dev.parent = &pdev->dev;
		b2->sysdata = &sd;
		b2->ops = &ops;
		ret = pci_host_probe(b2);
		pci_lock_rescan_remove();
		pci_unlock_rescan_remove();
		pr_info("PCITEST failedscan %d\n", ret);
		return 0;
	}

	schedule_work(&work);
	ret = pci_host_probe(bridge);
	pr_info("PCITEST probe %d\n", ret);
	flush_work(&work);
	dev = pci_get_domain_bus_and_slot(sd.domain, 1, 0);
	pr_info("PCITEST endpoint %s\n", dev ? "found" : "missing");
	if (dev) {
		pr_info("PCITEST window %s\n", dev->resource[0].parent ? "yes" : "no");
		pr_info("PCITEST enable %d\n", pci_enable_device_mem(dev));
		pci_dev_put(dev);
	}
	return 0;
}
module_init(host_init);
MODULE_DESCRIPTION("PCI host bridge whose endpoint gets power during the probe");
MODULE_LICENSE("GPL");
