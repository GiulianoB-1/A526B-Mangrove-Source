/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_BTFM_SLIM_A52_H
#define _LINUX_BTFM_SLIM_A52_H
#include <linux/types.h>
#ifdef CONFIG_A52_NGD_LEGACY
struct slim_controller;
struct slim_eaddr;
bool a52_bt_t1_enabled(void);
struct slim_controller *a52_ngd_get_controller(void);
int a52_bt_get_eaddrs(struct slim_eaddr *pgd, struct slim_eaddr *ifd);
#endif
#ifdef CONFIG_A52_BTFM_T1
bool a52_bt_power_is_on(void);
int a52_btfm_register_driver(void);
int a52_btfm_slim_test(void);
#endif
#endif
