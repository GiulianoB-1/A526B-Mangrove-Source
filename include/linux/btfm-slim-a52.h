/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_BTFM_SLIM_A52_H
#define _LINUX_BTFM_SLIM_A52_H
#include <linux/types.h>
#ifdef CONFIG_A52_NGD_LEGACY
bool a52_bt_t1_enabled(void);
#endif
#ifdef CONFIG_A52_BTFM_T1
bool a52_bt_power_is_on(void);
int a52_btfm_register_driver(void);
int a52_btfm_slim_test(void);
#endif
#endif
