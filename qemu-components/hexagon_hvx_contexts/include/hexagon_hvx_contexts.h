/*
 * Copyright (c) 2026 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <memory>
#include <vector>

#include <systemc>
#include <cci_configuration>

#include <qemu-instance.h>
#include <module_factory_registery.h>

#include <hexagon_hmx_context.h>
#include <hexagon_hvx_context.h>

/*
 * All the HVX contexts of a core, numbered from 0, and its HMX context if it
 * has one, for platforms that are described with a configuration language:
 * it can pass one object to a CPU, but not a variable number of them.  The
 * CPU links each of the contexts separately.
 */
class hexagon_hvx_contexts : public sc_core::sc_module
{
public:
    cci::cci_param<uint32_t> p_num_contexts;
    cci::cci_param<bool> p_hmx_present;

    hexagon_hvx_contexts(const sc_core::sc_module_name& name, sc_core::sc_object* o)
        : hexagon_hvx_contexts(name, *(dynamic_cast<QemuInstance*>(o)))
    {
    }

    hexagon_hvx_contexts(const sc_core::sc_module_name& name, QemuInstance& inst)
        : sc_core::sc_module(name)
        , p_num_contexts("num_contexts", 0, "number of HVX contexts (config table EXT_CONTEXTS)")
        , p_hmx_present("hmx_present", false, "the core has an HMX context (config table COPROC2 entry)")
        , m_contexts("context", p_num_contexts.get_value(),
                     [&inst](const char* n, size_t i) { return new hexagon_hvx_context(n, inst, i); })
    {
        if (p_hmx_present) {
            m_hmx = std::make_unique<hexagon_hmx_context>("hmx_context", inst);
        }
    }

    size_t size() const { return m_contexts.size(); }
    hexagon_hvx_context& operator[](size_t i) { return m_contexts[i]; }

    /* The HMX context of the core, or nullptr if it has none */
    hexagon_hmx_context* hmx() { return m_hmx.get(); }

private:
    sc_core::sc_vector<hexagon_hvx_context> m_contexts;
    std::unique_ptr<hexagon_hmx_context> m_hmx;
};

extern "C" void module_register();
