/* SPDX-License-Identifier: MIT */
#ifndef _SHIM_LINUX_DELAY_H
#define _SHIM_LINUX_DELAY_H
#define mdelay(ms) do { } while (0)
#define udelay(us) do { } while (0)
#define msleep(ms) do { } while (0)
#endif
