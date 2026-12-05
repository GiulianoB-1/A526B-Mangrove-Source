// SPDX-License-Identifier: GPL-2.0
/* Review21: read-only TG node, one DMA owner, no OF changesets. */
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/mutex.h>
#include <linux/btfm-slim-a52.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/iommu.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/slimbus.h>
#include <linux/dma/qcom-bam-a52.h>
#include "a52-ngd-legacy.h"

#define A52_NGD_ADDR 0x03ac0000
#define A52_NGD_SIZE 0x2c000
#define A52_BAM_ADDR 0x03a84000
#define A52_BAM_SIZE 0x2a000
#define A52_BAM_REV 0x1000
#define A52_BAM_PIPES 0x1008
#define A52_BAM_EE1 0x400c
#define A52_SID 0x1026

struct a52_ngd_bam {
	struct device *owner;
	u32 rx, tx, pipes, ees, mask;
};
static DEFINE_MUTEX(a52_t1_enable_lock);
static bool a52_t1_attempted, a52_t1_active, a52_wrapper_bound;
static bool a52_wrapper_probe_attempted;
static struct slim_eaddr a52_pgd, a52_ifd;

bool a52_bt_t1_enabled(void)
{
	return smp_load_acquire(&a52_t1_active);
}

int a52_bt_get_eaddrs(struct slim_eaddr *pgd, struct slim_eaddr *ifd)
{
	if (!a52_bt_t1_enabled())
		return -ENODEV;
	*pgd = a52_pgd;
	*ifd = a52_ifd;
	return 0;
}

static int a52_read_ea(struct device_node *np, const char *name, u8 index,
		       struct slim_eaddr *ea)
{
	const u8 *v;
	int len;

	v = of_get_property(np, name, &len);
	if (!v || len != 6 || v[0] != 0 || v[1] != index ||
	    v[2] != 0x20 || v[3] != 2 || v[4] != 0x17 || v[5] != 2)
		return -EINVAL;
	ea->instance = v[0];
	ea->dev_index = v[1];
	ea->prod_code = v[2] | (v[3] << 8);
	ea->manf_id = v[4] | (v[5] << 8);
	return 0;
}

static int a52_wrapper_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node, *codec, *irq;
	struct of_phandle_args spec;
	struct iommu_domain *domain;
	struct iommu_fwspec *fwspec;
	struct a52_ngd_platform_data data = {};
	struct resource *mem, *bam;
	struct platform_device *child;
	const char *mode;
	u32 id, intr[6], cells[4];
	int ret, bam_irq;

	if (READ_ONCE(a52_wrapper_bound) || !np ||
	    strcmp(dev_name(dev), "3ac0000.slim") ||
	    !of_device_is_available(np) ||
	    of_n_addr_cells(np) != 1 || of_n_size_cells(np) != 1 ||
	    of_property_read_u32(np, "cell-index", &id) || id != 1 ||
	    of_property_count_u32_elems(np, "reg") != 4 ||
	    of_property_read_u32_array(np, "reg", cells, 4) ||
	    cells[0] != A52_NGD_ADDR || cells[1] != A52_NGD_SIZE ||
	    cells[2] != A52_BAM_ADDR || cells[3] != A52_BAM_SIZE ||
	    of_property_count_u32_elems(np, "interrupts") != 6 ||
	    of_property_read_u32_array(np, "interrupts", intr, 6) ||
	    intr[0] || intr[1] != 163 || intr[2] != 4 ||
	    intr[3] || intr[4] != 164 || intr[5] != 4 ||
	    of_property_read_string(np, "qcom,iommu-dma", &mode) ||
	    strcmp(mode, "fastmap") ||
	    of_property_read_u32(np, "qcom,ea-pc", &id) || id != 0x380)
		return -EINVAL;
	irq = of_irq_find_parent(np);
	if (!irq)
		return -EINVAL;
	ret = of_property_read_u32(irq, "#interrupt-cells", &id);
	of_node_put(irq);
	if (ret || id != 3)
		return -EINVAL;
	if (xchg(&a52_wrapper_probe_attempted, true))
		return -ENODEV;
	ret = of_parse_phandle_with_args(np, "iommus", "#iommu-cells", 0, &spec);
	if (ret)
		return -EINVAL;
	ret = spec.args_count == 2 && spec.args[0] == A52_SID &&
	      spec.args[1] == 0 && spec.np->phandle ? 0 : -EINVAL;
	of_node_put(spec.np);
	if (ret || of_count_phandle_with_args(np, "iommus", "#iommu-cells") != 1)
		return -EINVAL;
	domain = iommu_get_domain_for_dev(dev);
	fwspec = dev_iommu_fwspec_get(dev);
	if (!domain || domain->type != IOMMU_DOMAIN_DMA ||
	    !fwspec || fwspec->num_ids != 1 || fwspec->ids[0] != A52_SID)
		return -ENODEV;

	mem = platform_get_resource_byname(pdev, IORESOURCE_MEM, "slimbus_physical");
	bam = platform_get_resource_byname(pdev, IORESOURCE_MEM, "slimbus_bam_physical");
	data.irq = platform_get_irq_byname(pdev, "slimbus_irq");
	bam_irq = platform_get_irq_byname(pdev, "slimbus_bam_irq");
	if (!mem || !bam || mem->start != A52_NGD_ADDR ||
	    resource_size(mem) != A52_NGD_SIZE || bam->start != A52_BAM_ADDR ||
	    resource_size(bam) != A52_BAM_SIZE || data.irq <= 0 ||
	    bam_irq <= 0 || data.irq == bam_irq)
		return -EINVAL;
	codec = of_get_compatible_child(np, "qcom,btfmslim_slave");
	if (!codec)
		return -ENODEV;
	ret = a52_read_ea(codec, "elemental-addr", 1, &a52_pgd);
	if (!ret)
		ret = a52_read_ea(codec, "qcom,btfm-slim-ifd-elemental-addr",
				  0, &a52_ifd);
	of_node_put(codec);
	if (ret)
		return ret;

	/* The existing OF device is the only DMA owner. Children have no OF node. */
	data.owner = dev;
	data.mem = mem;
	data.instance = 1;
	data.a52_legacy = true;
	child = platform_device_alloc("qcom,slim-ngd-ctrl", 1);
	if (!child)
		return -ENOMEM;
	child->dev.parent = dev;
	ret = platform_device_add_data(child, &data, sizeof(data));
	if (!ret)
		ret = platform_device_add(child);
	if (ret) {
		platform_device_put(child);
		return ret;
	}
	/* A successful add is not proof of a bound driver. */
	if (!child->dev.driver) {
		platform_device_unregister(child);
		return -ENODEV;
	}
	WRITE_ONCE(a52_wrapper_bound, true);
	dev_info(dev, "P490 NGD_WRAPPER rc=0 owner=%s ctrl=%s sid=0x1026\n",
		 dev_name(dev), dev_name(&child->dev));
	return 0;
}

static const struct of_device_id a52_wrapper_match[] = {
	{ .compatible = "qcom,slim-ngd" },
	{}
};
static struct platform_driver a52_wrapper_driver = {
	.probe = a52_wrapper_probe,
	.driver = {
		.name = "a52-ngd-wrapper",
		.of_match_table = a52_wrapper_match,
		.suppress_bind_attrs = true,
		.probe_type = PROBE_FORCE_SYNCHRONOUS,
	},
};

static ssize_t enable_store(struct kobject *kobj, struct kobj_attribute *attr,
			    const char *buf, size_t count)
{
	int ret;

	if (!sysfs_streq(buf, "1"))
		return -EINVAL;
	mutex_lock(&a52_t1_enable_lock);
	if (a52_t1_attempted) {
		ret = -EALREADY;
		goto out;
	}
	a52_t1_attempted = true;
	ret = a52_ngd_register_driver();
#ifdef CONFIG_A52_BTFM_T1
	if (!ret)
		ret = a52_btfm_register_driver();
#endif
	if (!ret)
		ret = platform_driver_register(&a52_wrapper_driver);
	if (!ret && !READ_ONCE(a52_wrapper_bound))
		ret = -ENODEV;
	if (ret)
		pr_err("P490 NGD_WRAPPER rc=%d\n", ret);
	else
		smp_store_release(&a52_t1_active, true);
	pr_info("P490 T1_ENABLE rc=%d\n", ret);
out:
	mutex_unlock(&a52_t1_enable_lock);
	return ret ? ret : count;
}

static struct kobj_attribute a52_t1_enable_attr =
	__ATTR(enable, 0200, NULL, enable_store);

#ifdef CONFIG_A52_BTFM_T1
/* One synchronous diagnostic per explicit root write; no stream setup. */
static ssize_t btfm_test_store(struct kobject *kobj,
			       struct kobj_attribute *attr,
			       const char *buf, size_t count)
{
	int ret;

	if (!sysfs_streq(buf, "1"))
		return -EINVAL;
	if (!a52_bt_t1_enabled() || !a52_bt_power_is_on())
		ret = -EHOSTDOWN;
	else
		ret = a52_btfm_slim_test();
	pr_info("P490 SLIM_TEST rc=%d\n", ret);
	return ret ? ret : count;
}

static struct kobj_attribute a52_btfm_test_attr =
	__ATTR(btfm_test, 0200, NULL, btfm_test_store);
#endif

static int __init a52_ngd_legacy_init(void)
{
	struct kobject *kobj;
	int ret;

	kobj = kobject_create_and_add("a52_bt_t1", kernel_kobj);
	if (!kobj)
		return -ENOMEM;
	ret = sysfs_create_file(kobj, &a52_t1_enable_attr.attr);
	if (ret)
		goto err;
#ifdef CONFIG_A52_BTFM_T1
	ret = sysfs_create_file(kobj, &a52_btfm_test_attr.attr);
	if (ret) {
		sysfs_remove_file(kobj, &a52_t1_enable_attr.attr);
		goto err;
	}
#endif
	return 0;
err:
	kobject_put(kobj);
	return ret;
}
late_initcall(a52_ngd_legacy_init);

static int a52_read_bam(u32 status, struct a52_ngd_bam *b)
{
	void __iomem *base;
	u32 rev, attrs;

	base = ioremap(A52_BAM_ADDR, A52_BAM_SIZE);
	if (!base)
		return -ENOMEM;
	rev = readl_relaxed(base + A52_BAM_REV);
	b->pipes = readl_relaxed(base + A52_BAM_PIPES) & 0xff;
	attrs = readl_relaxed(base + A52_BAM_EE1);
	iounmap(base);
	pr_info("P490 BAM_HW rev=0x%x pipes=%u ee_attr=0x%x status=0x%x\n",
		rev, b->pipes, attrs, status);
	b->ees = (rev >> 8) & 0xf;
	b->rx = (status & 0x3fc) >> 2;
	b->tx = b->rx + 1;
	if ((rev & 0xff) < 2 || (rev & 0xff) > 0x2f ||
	    b->ees < 2 || !b->pipes || b->pipes > 31 ||
	    b->tx >= b->pipes || b->tx >= 31 ||
	    !(attrs & BIT(31)))
		return -ENODEV;
	b->mask = BIT(b->rx) | BIT(b->tx);
	if ((attrs & b->mask) != b->mask ||
	    0x13800 + b->tx * 0x1000 + 0x100 > A52_BAM_SIZE)
		return -EPERM;
	return 0;
}

/* Called only after QMI power ACK; the wrapper owns every DMA mapping. */
int a52_ngd_bam_prepare(struct device *dev, u32 status,
		       struct a52_ngd_bam **state)
{
	struct a52_ngd_bam hw = {}, *b;
	struct a52_ngd_platform_data *data = dev_get_platdata(dev);
	struct platform_device *owner;
	struct resource *mem;
	struct qcom_bam_a52_pdata pd;
	int ret;

	if (!data || !data->a52_legacy || !data->owner ||
	    dev->parent != data->owner)
		return -EINVAL;
	if (qcom_bam_a52_mmio_blocked())
		return -EHOSTDOWN;
	ret = a52_read_bam(status, &hw);
	if (ret)
		return ret;
	if (qcom_bam_a52_mmio_blocked())
		return -EHOSTDOWN;
	dev_info(dev, "P490 NGD_PIPES rx=%u tx=%u owned=0x%x\n",
		 hw.rx, hw.tx, hw.mask);
	if (*state) {
		b = *state;
		if (b->rx != hw.rx || b->tx != hw.tx || b->pipes != hw.pipes ||
		    b->ees != hw.ees || b->mask != hw.mask)
			return -ESTALE;
		return 0;
	}
	owner = to_platform_device(data->owner);
	mem = platform_get_resource_byname(owner, IORESOURCE_MEM,
					   "slimbus_bam_physical");
	pd.irq = platform_get_irq_byname(owner, "slimbus_bam_irq");
	if (!mem || pd.irq <= 0)
		return -EINVAL;
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	*b = hw;
	b->owner = data->owner;
	pd.mem = mem;
	pd.client = dev;
	pd.pipes = b->pipes;
	pd.ees = b->ees;
	pd.mask = b->mask;
	pd.rx = b->rx;
	pd.tx = b->tx;
	ret = qcom_bam_a52_register(owner, &pd);
	if (ret) {
		kfree(b);
		return ret;
	}
	*state = b;
	dev_info(dev, "P490 BAM_PROBE ee=1 pipes=%u ees=%u rc=0\n",
		 b->pipes, b->ees);
	return 0;
}

/* T1 is one-shot, retain registered provider until reboot on failure. */
void a52_ngd_bam_destroy(struct device *dev, struct a52_ngd_bam **state)
{
	if (*state)
		dev_info(dev, "P490 BAM_RETAIN diagnostic lifetime\n");
}
void a52_ngd_bam_quarantine(struct a52_ngd_bam *state)
{
	if (state)
		qcom_bam_a52_quarantine(state->owner);
}
void a52_ngd_bam_block_mmio(void)
{
	qcom_bam_a52_block_mmio();
}
