/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _A52_NGD_LEGACY_H
#define _A52_NGD_LEGACY_H
#include <linux/types.h>
#include <linux/errno.h>
struct device;
struct resource;
struct a52_ngd_bam;
struct a52_ngd_platform_data {
	struct device *owner;
	struct resource *mem;
	int irq;
	u32 instance;
	bool a52_legacy;
};
#ifdef CONFIG_A52_NGD_LEGACY
int a52_ngd_register_driver(void);
int a52_ngd_bam_prepare(struct device *dev, u32 status,
		       struct a52_ngd_bam **state);
void a52_ngd_bam_destroy(struct device *dev, struct a52_ngd_bam **state);
void a52_ngd_bam_quarantine(struct a52_ngd_bam *state);
void a52_ngd_bam_block_mmio(void);
#else
static inline int a52_ngd_bam_prepare(struct device *dev, u32 status,
				      struct a52_ngd_bam **state)
{
	return -EOPNOTSUPP;
}
static inline void a52_ngd_bam_destroy(struct device *dev,
				       struct a52_ngd_bam **state) { }
static inline void a52_ngd_bam_quarantine(struct a52_ngd_bam *state) { }
static inline void a52_ngd_bam_block_mmio(void) { }
#endif
#endif
