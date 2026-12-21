/* SPDX-License-Identifier: GPL-2.0 */
/*
 * kiln_identity.h - contracted interface of the driver-identity node.
 *
 * The implementer of the amdxdna replacement module's module_init/module_exit
 * calls these two functions. kiln_identity_init() must run from module init,
 * before and independently of any device bind; kiln_identity_exit() must run
 * from module exit.
 *
 * Copyright (C) 2026, Advanced Micro Devices, Inc.
 */
#ifndef _KILN_IDENTITY_H
#define _KILN_IDENTITY_H

int kiln_identity_init(void);
void kiln_identity_exit(void);

#endif /* _KILN_IDENTITY_H */
