/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _QCOM_BAM_A52_H
#define _QCOM_BAM_A52_H
#include <linux/types.h>
struct device;
/* Stop software access; does not prove remote hardware reset. */
void qcom_bam_a52_quarantine(struct device *dev);
void qcom_bam_a52_block_mmio(void);
struct platform_device;
struct resource;
struct qcom_bam_a52_pdata {
	struct resource *mem;
	struct device *client;
	int irq;
	u32 pipes, ees, mask, rx, tx;
};
bool qcom_bam_a52_mmio_blocked(void);
int qcom_bam_a52_register(struct platform_device *owner,
			  const struct qcom_bam_a52_pdata *pd);
#endif
