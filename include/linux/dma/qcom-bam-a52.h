/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _QCOM_BAM_A52_H
#define _QCOM_BAM_A52_H
struct device;
/* Stop software access; does not prove remote hardware reset. */
void qcom_bam_a52_quarantine(struct device *dev);
void qcom_bam_a52_block_mmio(void);
int qcom_bam_a52_register(void);
#endif
