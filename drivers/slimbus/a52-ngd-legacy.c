// SPDX-License-Identifier: GPL-2.0
/*
 * A52 Lagoon legacy SLIMbus runtime OF translation.
 * Hardware discovery is called ONLY by the NGD owner after a QMI power ACK.
 * No DTB/DTBO write, no SPS, no QMI client, no global BAM reset.
 */
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/mutex.h>
#include <linux/btfm-slim-a52.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/iommu.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/bitops.h>
#include "a52-ngd-legacy.h"
#include <linux/dma/qcom-bam-a52.h>

#define A52_NGD_ADDR	0x03ac0000
#define A52_NGD_SIZE	0x2c000
#define A52_BAM_ADDR	0x03a84000
#define A52_BAM_SIZE	0x2a000
#define A52_BAM_REV	0x1000
#define A52_BAM_PIPES	0x1008
#define A52_BAM_EE1	0x400c
#define A52_SID		0x1026
/* OF resolver reserves 0xdeadbeef as an illegal phandle. */
#define A52_BAD_PHANDLE	0xdeadbeefU

struct a52_ngd_graph {
	struct of_changeset changes;
	struct device_node *node[4];
};
struct a52_ngd_bam {
	struct of_changeset changes;
	struct device_node *node;
	struct property *dmas, *names;
	u32 rx, tx, pipes, ees, mask;
};
static struct a52_ngd_graph graph;
static DEFINE_MUTEX(a52_t1_enable_lock);
static bool a52_t1_attempted;
static bool a52_t1_active;

bool a52_bt_t1_enabled(void)
{
	return READ_ONCE(a52_t1_active);
}

/* Detached dynamic nodes own their property lists from allocation onward. */
static struct property *a52_prop(const char *name, const void *value, int len)
{
	struct property *p = kzalloc(sizeof(*p), GFP_KERNEL);

	if (!p)
		return NULL;
	p->name = kstrdup(name, GFP_KERNEL);
	p->value = kmemdup(value, len, GFP_KERNEL);
	if (!p->name || !p->value) {
		kfree(p->name);
		kfree(p->value);
		kfree(p);
		return NULL;
	}
	p->length = len;
	of_property_set_flag(p, OF_DYNAMIC);
	return p;
}

static void a52_free_prop(struct property *p)
{
	if (p) {
		kfree(p->name);
		kfree(p->value);
		kfree(p);
	}
}

static int a52_add(struct device_node *np, const char *name,
		   const void *value, int len)
{
	struct property *p = a52_prop(name, value, len);

	if (!p)
		return -ENOMEM;
	p->next = np->properties;
	np->properties = p;
	return 0;
}

static int a52_u32(struct device_node *np, const char *name, u32 v)
{
	__be32 cell = cpu_to_be32(v);

	return a52_add(np, name, &cell, sizeof(cell));
}

static int a52_str(struct device_node *np, const char *name, const char *v)
{
	return a52_add(np, name, v, strlen(v) + 1);
}

static struct device_node *a52_node(struct device_node *parent,
				    const char *unit, const char *name)
{
	struct device_node *np = kzalloc(sizeof(*np), GFP_KERNEL);

	if (!np)
		return NULL;
	np->full_name = kstrdup(unit, GFP_KERNEL);
	if (!np->full_name) {
		kfree(np);
		return NULL;
	}
	np->parent = parent;
	of_node_set_flag(np, OF_DYNAMIC);
	of_node_set_flag(np, OF_DETACHED);
	of_node_init(np);
	if (a52_str(np, "name", name)) {
		of_node_put(np);
		return NULL;
	}
	return np;
}

/* Match the exact recovered TG DT, not any arbitrary qcom,slim-ngd. */
static struct device_node *a52_legacy(void)
{
	static const u8 pgd[] = {0, 1, 0x20, 2, 0x17, 2};
	static const u8 ifd[] = {0, 0, 0x20, 2, 0x17, 2};
	struct device_node *np, *codec, *irq;
	struct platform_device *pdev;
	struct of_phandle_args spec;
	struct resource reg;
	const u8 *v;
	u32 cells[4], id, intr[6];
	int len, ret;
	bool valid = false;

	np = of_find_compatible_node(NULL, NULL, "qcom,slim-ngd");
	if (!np)
		return ERR_PTR(-ENODEV);
	if (!of_device_is_available(np) ||
	    of_n_addr_cells(np) != 1 || of_n_size_cells(np) != 1 ||
	    of_property_read_u32(np, "cell-index", &id) || id != 1 ||
	    of_property_count_u32_elems(np, "reg") != 4 ||
	    of_property_read_u32_array(np, "reg", cells, 4) ||
	    cells[0] != A52_NGD_ADDR || cells[1] != A52_NGD_SIZE ||
	    cells[2] != A52_BAM_ADDR || cells[3] != A52_BAM_SIZE ||
	    of_address_to_resource(np, 0, &reg) ||
	    reg.start != A52_NGD_ADDR || resource_size(&reg) != A52_NGD_SIZE ||
	    of_address_to_resource(np, 1, &reg) ||
	    reg.start != A52_BAM_ADDR || resource_size(&reg) != A52_BAM_SIZE ||
	    of_property_count_u32_elems(np, "interrupts") != 6 ||
	    of_property_read_u32_array(np, "interrupts", intr, 6) ||
	    intr[0] || intr[1] != 163 || intr[2] != 4 ||
	    intr[3] || intr[4] != 164 || intr[5] != 4)
		goto fail;
	irq = of_irq_find_parent(np);
	if (!irq)
		goto fail;
	ret = of_property_read_u32(irq, "#interrupt-cells", &id);
	of_node_put(irq);
	if (ret || id != 3)
		goto fail;
	ret = of_parse_phandle_with_args(np, "iommus", "#iommu-cells", 0, &spec);
	if (ret)
		goto fail;
	valid = spec.args_count == 2 && spec.args[0] == A52_SID &&
		spec.args[1] == 0 && spec.np->phandle;
	of_node_put(spec.np);
	if (!valid)
		goto fail;
	codec = of_get_compatible_child(np, "qcom,btfmslim_slave");
	if (!codec)
		goto fail;
	v = of_get_property(codec, "elemental-addr", &len);
	valid = v && len == sizeof(pgd) && !memcmp(v, pgd, sizeof(pgd));
	v = of_get_property(codec, "qcom,btfm-slim-ifd-elemental-addr", &len);
	valid = valid && v && len == sizeof(ifd) && !memcmp(v, ifd, sizeof(ifd));
	of_node_put(codec);
	if (!valid)
		goto fail;
	/* Leave the legacy node and any unbound platform device untouched. */
	pdev = of_find_device_by_node(np);
	if (pdev) {
		device_lock(&pdev->dev);
		valid = !pdev->dev.driver;
		device_unlock(&pdev->dev);
		put_device(&pdev->dev);
		if (!valid)
			goto fail;
	}
	return np;
fail:
	of_node_put(np);
	return ERR_PTR(-EINVAL);
}

static int a52_resources(struct device_node *np, struct device_node *legacy,
			 unsigned int index)
{
	struct device_node *irq = of_irq_find_parent(legacy);
	const __be32 *reg, *intr;
	int len, ret = -EINVAL;

	if (!irq)
		return -EINVAL;
	reg = of_get_property(legacy, "reg", &len);
	if (!reg || len != 4 * sizeof(*reg))
		goto out;
	intr = of_get_property(legacy, "interrupts", &len);
	if (!intr || len != 6 * sizeof(*intr) || !irq->phandle)
		goto out;
	ret = a52_add(np, "reg", reg + index * 2, 2 * sizeof(*reg));
	if (!ret)
		ret = a52_add(np, "interrupts", intr + index * 3, 3 * sizeof(*intr));
	if (!ret)
		ret = a52_u32(np, "interrupt-parent", irq->phandle);
out:
	of_node_put(irq);
	return ret;
}

/* Complete all node properties before the attach notifier can probe. */
static int a52_register_graph(void)
{
	struct device_node *legacy = a52_legacy();
	struct device_node *parent, *existing;
	struct platform_device *pdev;
	__be32 pgd_reg[] = {cpu_to_be32(1), 0};
	__be32 ifd_reg[] = {0, 0};
	int i, ret = -ENOMEM;

	if (IS_ERR(legacy))
		return PTR_ERR(legacy);
	parent = of_get_parent(legacy);
	if (!parent) {
		ret = -EINVAL;
		goto out_legacy;
	}
	existing = of_get_child_by_name(parent, "a52-slim-ngd");
	if (existing) {
		of_node_put(existing);
		ret = -EEXIST;
		goto out_parent;
	}
	of_changeset_init(&graph.changes);
	graph.node[0] = a52_node(parent, "a52-slim-ngd@3ac0000", "a52-slim-ngd");
	if (!graph.node[0])
		goto out_free;
	graph.node[1] = a52_node(graph.node[0], "ngd@1", "ngd");
	if (!graph.node[1])
		goto out_free;
	graph.node[2] = a52_node(graph.node[1], "codec@1", "codec");
	graph.node[3] = a52_node(graph.node[1], "ifd@0", "ifd");
	if (!graph.node[2] || !graph.node[3])
		goto out_free;
	ret = a52_resources(graph.node[0], legacy, 0);
	if (ret)
		goto out_free;
#define ADD(expr) do { ret = (expr); if (ret) goto out_free; } while (0)
	ADD(a52_str(graph.node[0], "compatible", "qcom,slim-ngd-v1.5.0"));
	ADD(a52_add(graph.node[0], "a52,legacy-ngd", "", 0));
	ADD(a52_u32(graph.node[0], "#address-cells", 1));
	ADD(a52_u32(graph.node[0], "#size-cells", 0));
	ADD(a52_u32(graph.node[1], "reg", 1));
	ADD(a52_u32(graph.node[1], "#address-cells", 2));
	ADD(a52_u32(graph.node[1], "#size-cells", 0));
	ADD(a52_str(graph.node[2], "compatible", "slim217,220"));
	ADD(a52_add(graph.node[2], "reg", pgd_reg, sizeof(pgd_reg)));
	ADD(a52_add(graph.node[2], "a52,btfm-pgd", "", 0));
	ADD(a52_str(graph.node[3], "compatible", "slim217,220"));
	ADD(a52_add(graph.node[3], "reg", ifd_reg, sizeof(ifd_reg)));
	for (i = 0; i < ARRAY_SIZE(graph.node); i++)
		ADD(of_changeset_attach_node(&graph.changes, graph.node[i]));
#undef ADD
	ret = of_changeset_apply(&graph.changes);
	if (!ret) {
		pdev = of_find_device_by_node(graph.node[0]);
		if (!pdev) {
			/* Targeted creation only when notifier did not populate. */
			struct platform_device *bus = of_find_device_by_node(parent);

			pdev = of_platform_device_create(graph.node[0], NULL,
							 bus ? &bus->dev : NULL);
			if (bus)
				put_device(&bus->dev);
			if (pdev)
				get_device(&pdev->dev);
		}
		if (pdev) {
			bool bound;

			device_lock(&pdev->dev);
			bound = !!pdev->dev.driver;
			device_unlock(&pdev->dev);
			put_device(&pdev->dev);
			if (!bound) {
				ret = -EPROBE_DEFER;
				goto out_revert;
			}
			pr_info("P490 NGD_ADAPTER rc=0\n");
			/* Built-in graph stays alive for kernel lifetime. */
			of_node_put(parent);
			of_node_put(legacy);
			return 0;
		}
		ret = -ENODEV;
	}
out_revert:
	/* An attach notifier can fail after the nodes are already live. */
	if (!of_node_check_flag(graph.node[0], OF_DETACHED)) {
		if (of_changeset_revert(&graph.changes)) {
			pr_err("P490 NGD_ADAPTER rollback failed; retain live references\n");
			goto out_parent;
		}
	}
out_free:
	of_changeset_destroy(&graph.changes);
	for (i = ARRAY_SIZE(graph.node) - 1; i >= 0; i--) {
		of_node_put(graph.node[i]);
		graph.node[i] = NULL;
	}
out_parent:
	of_node_put(parent);
out_legacy:
	of_node_put(legacy);
	return ret;
}

/* No hardware, OF graph, or provider registration from boot init. */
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
	a52_t1_attempted = true; /* consume even on failure; reboot to retry */
	/* Register only the T1 drivers after the explicit root write.
	 * The A52 probe guards exclude existing unrelated DT nodes.
	 */
	ret = qcom_bam_a52_register();
	if (!ret)
		ret = a52_ngd_register_driver();
#ifdef CONFIG_A52_BTFM_T1
	if (!ret)
		ret = a52_btfm_register_driver();
#endif
	if (!ret)
		ret = a52_register_graph();
	if (ret)
		pr_err("P490 NGD_ADAPTER rc=%d\n", ret);
	else
		WRITE_ONCE(a52_t1_active, true);
	pr_info("P490 T1_ENABLE rc=%d\n", ret);
	/* No unregister/automatic retry: T1 lifetime is until reboot. */
out:
	mutex_unlock(&a52_t1_enable_lock);
	return ret ? ret : count;
}

static struct kobj_attribute a52_t1_enable_attr =
	__ATTR(enable, 0200, NULL, enable_store);

static int __init a52_ngd_legacy_init(void)
{
	struct kobject *kobj;
	int ret;

	kobj = kobject_create_and_add("a52_bt_t1", kernel_kobj);
	if (!kobj)
		return -ENOMEM;
	ret = sysfs_create_file(kobj, &a52_t1_enable_attr.attr);
	if (ret)
		kobject_put(kobj);
	return ret;
}
late_initcall(a52_ngd_legacy_init);

/* No fixed pipe count: derive geometry and EE1 ownership while powered. */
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

static int a52_bam_phandle(u32 *handle)
{
	struct device_node *np;
	u32 max = 0;

	/* One built-in adapter, no overlay support in the intended config. */
	if (IS_ENABLED(CONFIG_OF_OVERLAY))
		return -EOPNOTSUPP;
	for_each_of_allnodes(np)
		if (np->phandle > max && np->phandle != A52_BAD_PHANDLE)
			max = np->phandle;
	if (max >= U32_MAX - 1 || max + 1 == A52_BAD_PHANDLE)
		return -ENOSPC;
	*handle = max + 1;
	return 0;
}

/*
 * Called by NGD after successful QMI power-on, before requesting DMA.
 * Provider registration and OF changeset notification are synchronous.
 * A deferred provider is a real failure, not a reason to busy-wait.
 */
int a52_ngd_bam_prepare(struct device *dev, u32 status,
		       struct a52_ngd_bam **state)
{
	struct a52_ngd_bam hw = {}, *b;
	struct device_node *legacy, *parent, *found;
	struct platform_device *pdev;
	struct iommu_domain *domain;
	const void *iommus;
	__be32 dmas[4];
	static const char names[] = "rx\0tx";
	u32 handle;
	int len, ret;

	ret = a52_read_bam(status, &hw);
	if (ret)
		return ret;
	dev_info(dev, "P490 NGD_PIPES rx=%u tx=%u owned=0x%x\n",
		 hw.rx, hw.tx, hw.mask);
	if (*state) {
		b = *state;
		if (b->rx != hw.rx || b->tx != hw.tx ||
		    b->pipes != hw.pipes || b->ees != hw.ees ||
		    b->mask != hw.mask)
			return -ESTALE;
		return 0;
	}
	legacy = a52_legacy();
	if (IS_ERR(legacy))
		return PTR_ERR(legacy);
	parent = of_get_parent(legacy);
	if (!parent) {
		ret = -EINVAL;
		goto out_legacy;
	}
	found = of_get_child_by_name(parent, "a52-slim-bam");
	if (found) {
		of_node_put(found);
		ret = -EEXIST;
		goto out_parent;
	}
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b) {
		ret = -ENOMEM;
		goto out_parent;
	}
	*b = hw;
	of_changeset_init(&b->changes);
	b->node = a52_node(parent, "a52-slim-bam@3a84000", "a52-slim-bam");
	if (!b->node) {
		ret = -ENOMEM;
		goto out_free;
	}
	ret = a52_bam_phandle(&handle);
	if (ret)
		goto out_free;
	iommus = of_get_property(legacy, "iommus", &len);
	if (!iommus || len != 3 * sizeof(__be32)) {
		ret = -EINVAL;
		goto out_free;
	}
#define ADD(expr) do { ret = (expr); if (ret) goto out_free; } while (0)
	ADD(a52_resources(b->node, legacy, 1));
	ADD(a52_str(b->node, "compatible", "qcom,bam-v1.7.0"));
	ADD(a52_u32(b->node, "phandle", handle));
	ADD(a52_u32(b->node, "#dma-cells", 1));
	ADD(a52_u32(b->node, "qcom,ee", 1));
	ADD(a52_u32(b->node, "num-channels", b->pipes));
	ADD(a52_u32(b->node, "qcom,num-ees", b->ees));
	ADD(a52_add(b->node, "qcom,controlled-remotely", "", 0));
	ADD(a52_add(b->node, "qcom,powered-remotely", "", 0));
	ADD(a52_add(b->node, "a52,legacy-slim-bam", "", 0));
	ADD(a52_u32(b->node, "a52,allowed-pipes", b->mask));
	ADD(a52_add(b->node, "iommus", iommus, len));
	ADD(of_changeset_attach_node(&b->changes, b->node));
#undef ADD
	ret = of_changeset_apply(&b->changes);
	if (ret)
		goto out_revert;
	found = of_find_node_by_phandle(handle);
	if (found != b->node) {
		of_node_put(found);
		ret = -EEXIST;
		goto out_revert;
	}
	of_node_put(found);
	pdev = of_find_device_by_node(b->node);
	if (!pdev) {
		ret = -EPROBE_DEFER;
		goto out_revert;
	}
	device_lock(&pdev->dev);
	domain = iommu_get_domain_for_dev(&pdev->dev);
	ret = (!pdev->dev.driver || !domain || domain->type != IOMMU_DOMAIN_DMA) ?
		-ENODEV : 0;
	device_unlock(&pdev->dev);
	put_device(&pdev->dev);
	if (ret)
		goto out_revert;
	dmas[0] = cpu_to_be32(handle);
	dmas[1] = cpu_to_be32(b->rx);
	dmas[2] = cpu_to_be32(handle);
	dmas[3] = cpu_to_be32(b->tx);
	if (of_find_property(dev->of_node, "dmas", NULL) ||
	    of_find_property(dev->of_node, "dma-names", NULL)) {
		ret = -EEXIST;
		goto out_revert;
	}
	b->dmas = a52_prop("dmas", dmas, sizeof(dmas));
	b->names = a52_prop("dma-names", names, sizeof(names));
	if (!b->dmas || !b->names) {
		ret = -ENOMEM;
		goto out_props;
	}
	ret = of_add_property(dev->of_node, b->dmas);
	if (ret)
		goto out_props;
	ret = of_add_property(dev->of_node, b->names);
	if (ret) {
		of_remove_property(dev->of_node, b->dmas);
		b->dmas = NULL; /* now owned by node deadprops */
		goto out_props;
	}
	*state = b;
	dev_info(dev, "P490 BAM_PROBE ee=1 pipes=%u ees=%u rc=0\n",
		 b->pipes, b->ees);
	of_node_put(parent);
	of_node_put(legacy);
	return 0;
out_props:
	a52_free_prop(b->dmas);
	a52_free_prop(b->names);
out_revert:
	if (!of_node_check_flag(b->node, OF_DETACHED) &&
	    of_changeset_revert(&b->changes)) {
		dev_err(dev, "P490 BAM rollback failed; retain live references\n");
		goto out_parent;
	}
out_free:
	of_changeset_destroy(&b->changes);
	of_node_put(b->node);
	kfree(b);
out_parent:
	of_node_put(parent);
out_legacy:
	of_node_put(legacy);
	return ret;
}

/* Caller must first stop message queues, synchronize DMA and release channels. */
void a52_ngd_bam_destroy(struct device *dev, struct a52_ngd_bam **state)
{
	struct a52_ngd_bam *b = *state;

	if (!b)
		return;
	of_remove_property(dev->of_node, b->names);
	of_remove_property(dev->of_node, b->dmas);
	if (of_changeset_revert(&b->changes)) {
		dev_err(dev, "P490 BAM teardown failed; retaining live references\n");
		return;
	}
	of_changeset_destroy(&b->changes);
	of_node_put(b->node);
	kfree(b);
	*state = NULL;
}

/* No DMA release or register writes after remote power is uncertain. */
void a52_ngd_bam_quarantine(struct a52_ngd_bam *state)
{
	struct platform_device *pdev;

	if (!state)
		return;
	pdev = of_find_device_by_node(state->node);
	if (pdev) {
		qcom_bam_a52_quarantine(&pdev->dev);
		put_device(&pdev->dev);
	}
}

void a52_ngd_bam_block_mmio(void)
{
	qcom_bam_a52_block_mmio();
}
