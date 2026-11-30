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
 * One HVX extension context of a Hexagon core.  A core has fewer contexts
 * than hardware threads and SSR:XA selects the one a thread uses, so they
 * belong to the core: create them next to the TLB and link each of them to
 * every CPU of the core with qemu_cpu_hexagon::add_hvx_context().  A CPU
 * without any context has no HVX.
 */
class hexagon_hvx_context : public QemuDevice
{
public:
    /* The context number, as SSR:XA selects it */
    cci::cci_param<uint32_t> p_index;

    hexagon_hvx_context(const sc_core::sc_module_name& name, sc_core::sc_object* o)
        : hexagon_hvx_context(name, *(dynamic_cast<QemuInstance*>(o)))
    {
    }

    hexagon_hvx_context(const sc_core::sc_module_name& n, QemuInstance& inst, uint32_t index = 0)
        : QemuDevice(n, inst, "hexagon-hvx-context"), p_index("index", index, "HVX context number (SSR:XA)")
    {
    }

    void before_end_of_elaboration() override
    {
        QemuDevice::before_end_of_elaboration();
        get_qemu_dev().set_prop_int("index", p_index);
    }

    void end_of_elaboration() override
    {
        QemuDevice::set_sysbus_as_parent_bus();
        QemuDevice::end_of_elaboration();
    }
};

extern "C" void module_register();
