/* SPDX-License-Identifier: GPL-2.0 */
/*
 * amdoss_identity.h - contracted interface of the driver-identity node.
 *
 * The implementer of the amdxdna replacement module's module_init/module_exit
 * calls these two functions. amdoss_identity_init() must run from module init,
 * before and independently of any device bind; amdoss_identity_exit() must run
 * from module exit.
 *
 * Copyright (C) 2026, Advanced Micro Devices, Inc.
 */
#ifndef _AMDOSS_IDENTITY_H
#define _AMDOSS_IDENTITY_H

int amdoss_identity_init(void);
void amdoss_identity_exit(void);

#endif /* _AMDOSS_IDENTITY_H */
