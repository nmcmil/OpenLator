// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-2-Clause

#ifndef OPENEMU_MGBA_CORE_H
#define OPENEMU_MGBA_CORE_H

#include "openlator_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Named entry point for directly linked tests and hosts. */
const OECoreAPI *oe_mgba_core_get_api(uint32_t host_abi_version);

/* Standard entry point used when this adapter is loaded as a core module. */
const OECoreAPI *oe_linux_core_get_api(uint32_t host_abi_version);

#ifdef __cplusplus
}
#endif

#endif
