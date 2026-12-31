/*
 * Copyright (c) 2026 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <device.h>
#include <qemu-instance.h>
#include <module_factory_registery.h>

/*
 * The HMX extension context of a Hexagon core.  There is one per core,
 * shared by all of its threads, so it is a device of its own: create it next
 * to the TLB and link it to every CPU of the core with
 * qemu_cpu_hexagon::set_hmx_context().  A CPU without an HMX context raises
 * "Illegal Execution of Secondary Coprocessor Instruction" on HMX
 * instructions.
 */
class hexagon_hmx_context : public QemuDevice
{
public:
    hexagon_hmx_context(const sc_core::sc_module_name& name, sc_core::sc_object* o)
        : hexagon_hmx_context(name, *(dynamic_cast<QemuInstance*>(o)))
    {
    }

    hexagon_hmx_context(const sc_core::sc_module_name& n, QemuInstance& inst)
        : QemuDevice(n, inst, "hexagon-hmx-context")
    {
    }

    void end_of_elaboration() override
    {
        QemuDevice::set_sysbus_as_parent_bus();
        QemuDevice::end_of_elaboration();
    }
};

extern "C" void module_register();
