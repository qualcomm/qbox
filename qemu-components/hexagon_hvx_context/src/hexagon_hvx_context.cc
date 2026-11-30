/*
 * Copyright (c) 2026 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <systemc>

#include <hexagon_hvx_context.h>

void module_register() { GSC_MODULE_REGISTER_C(hexagon_hvx_context, sc_core::sc_object*); }
