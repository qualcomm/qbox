/*
 * This file is part of libqbox
 * Copyright (c) 2022-2024 Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: GreenSocs 2021
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <string>
#include <functional>
#include <optional>

#include <libqemu-cxx/target/hexagon.h>

#include <module_factory_registery.h>
#include <libgssync.h>

#include <cpu.h>
#include <hexagon_globalreg.h>
#include <hexagon-l2vic.h>
#include <hexagon_tlb.h>
#include <hexagon_hmx_context.h>
#include <hexagon_hvx_context.h>
#include <hexagon_hvx_contexts.h>
#include <vector>

class qemu_cpu_hexagon : public QemuCpu
{
    cci::cci_broker_handle m_broker;
    hexagon_globalreg* p_hex_greg;
    hexagon_l2vic* m_l2vic;
    hexagon_tlb* m_hex_tlb;
    std::vector<hexagon_hvx_context*> m_hvx_contexts;
    hexagon_hmx_context* m_hmx_context = nullptr;

public:
    static constexpr qemu::Target ARCH = qemu::Target::HEXAGON;
    sc_core::sc_vector<QemuTargetSignalSocket> irq_in;

    qemu_cpu_hexagon(const sc_core::sc_module_name& name, sc_core::sc_object* o1, sc_core::sc_object* o2)
        : qemu_cpu_hexagon(name, *(dynamic_cast<QemuInstance*>(o1)), dynamic_cast<hexagon_globalreg*>(o2))
    {
    }
    qemu_cpu_hexagon(const sc_core::sc_module_name& name, sc_core::sc_object* o1, sc_core::sc_object* o2,
                     sc_core::sc_object* o3)
        : qemu_cpu_hexagon(name, *(dynamic_cast<QemuInstance*>(o1)), dynamic_cast<hexagon_globalreg*>(o2),
                           dynamic_cast<hexagon_l2vic*>(o3))
    {
    }
    qemu_cpu_hexagon(const sc_core::sc_module_name& name, sc_core::sc_object* o1, sc_core::sc_object* o2,
                     sc_core::sc_object* o3, sc_core::sc_object* o4)
        : qemu_cpu_hexagon(name, *(dynamic_cast<QemuInstance*>(o1)), dynamic_cast<hexagon_globalreg*>(o2),
                           dynamic_cast<hexagon_l2vic*>(o3), dynamic_cast<hexagon_tlb*>(o4))
    {
    }
    qemu_cpu_hexagon(const sc_core::sc_module_name& name, sc_core::sc_object* o1, sc_core::sc_object* o2,
                     sc_core::sc_object* o3, sc_core::sc_object* o4, sc_core::sc_object* o5)
        : qemu_cpu_hexagon(name, *(dynamic_cast<QemuInstance*>(o1)), dynamic_cast<hexagon_globalreg*>(o2),
                           dynamic_cast<hexagon_l2vic*>(o3), dynamic_cast<hexagon_tlb*>(o4))
    {
        if (auto* contexts = dynamic_cast<hexagon_hvx_contexts*>(o5)) {
            for (size_t i = 0; i < contexts->size(); ++i) {
                add_hvx_context(&(*contexts)[i]);
            }
            set_hmx_context(contexts->hmx());
        }
    }
    qemu_cpu_hexagon(const sc_core::sc_module_name& name, QemuInstance& inst, hexagon_globalreg* hex_greg = nullptr,
                     hexagon_l2vic* l2vic = nullptr, hexagon_tlb* tlb = nullptr)
        : QemuCpu(name, inst, "v67-hexagon")
        , m_broker(cci::cci_get_broker())
        , irq_in("irq_in", 8, [](const char* n, int i) { return new QemuTargetSignalSocket(n); })
        , p_cfgbase("config_table_addr", 0xffffffffULL, "config table address")
        , p_vp_mode("vp_mode", true, "override the vp_mode for testing")
        , p_semihosting("enable_semihosting", false, "enable semihosting for debugging/testing")
        , p_dsp_arch("dsp_arch", "v68", "DSP arch")
        , p_start_powered_off("start_powered_off", false,
                              "Start and reset the CPU "
                              "in powered-off state")
        , p_htid("htid", 0, "hardware thread id of this CPU (unique within the subsystem)")
        , p_dma_version("dma_version", UINT32_MAX,
                        "user DMA architecture version (config table DMA_VERSION); "
                        "leave unset for a core without the engine")
        , p_isdben_trusted("isdben_trusted", true, "isdben trusted")
        , p_isdben_secure("isdben_secure", true, "isdben secure")
        , p_hex_greg(hex_greg)
        , m_l2vic(l2vic)
        , m_hex_tlb(tlb)
    /*
     * We have no choice but to attach-suspend here. This is fixable but
     * non-trivial. It means that the SystemC kernel will never starve...
     */
    {
        for (int i = 0; i < irq_in.size(); ++i) {
            m_external_ev |= irq_in[i]->default_event();
        }
    }

    void set_hex_greg(hexagon_globalreg* greg) { p_hex_greg = greg; }
    void set_l2vic(hexagon_l2vic* l2vic) { m_l2vic = l2vic; }
    void set_hex_tlb(hexagon_tlb* tlb) { m_hex_tlb = tlb; }

    /*
     * Link one of the HVX contexts of the core to this CPU.  They are linked
     * in the order they are added, which has to be the order of their
     * SSR:XA numbers.  A CPU without any HVX context has no HVX.
     */
    void add_hvx_context(hexagon_hvx_context* ctx) { m_hvx_contexts.push_back(ctx); }

    /*
     * Link the HMX context of the core to this CPU.  The context is shared by
     * all the CPUs of the core.  A CPU without one has no HMX.
     */
    void set_hmx_context(hexagon_hmx_context* ctx) { m_hmx_context = ctx; }

    void before_end_of_elaboration() override
    {
        const std::string dsp_arch = p_dsp_arch.get_value();
        set_qom_type(dsp_arch + "-hexagon-cpu");
        // set the parameter config-table-addr 195 hexagon_testboard
        QemuCpu::before_end_of_elaboration();
        qemu::CpuHexagon cpu(get_qemu_dev());

        qemu::CpuHexagon::Rev_t dsp_rev = qemu::CpuHexagon::parse_dsp_arch(dsp_arch);
        if (dsp_rev == qemu::CpuHexagon::unknown_rev) {
            SCP_FATAL(())("Unrecognized Architecture Revision: " + dsp_arch);
        }
        cpu.set_prop_bool("start-powered-off", p_start_powered_off);
        cpu.set_prop_bool("virtual-platform-mode", p_vp_mode);
        cpu.set_prop_bool("enable-semihosting", p_semihosting);
        cpu.set_prop_int("htid", p_htid);
        if (p_dma_version != UINT32_MAX) {
            cpu.set_prop_int("dma-version", p_dma_version);
        }
        if (p_hex_greg) {
            p_hex_greg->before_end_of_elaboration();
            qemu::Device hex_greg_dev = p_hex_greg->get_qemu_dev();
            qemu::Device cpu_dev = get_qemu_dev();
            cpu_dev.set_prop_link("global-regs", hex_greg_dev);
            /* The PC the CPU starts executing from after a reset */
            cpu_dev.set_prop_int("exec-start-addr", p_hex_greg->p_hexagon_start_addr);
        }

        if (m_l2vic) {
            m_l2vic->before_end_of_elaboration();
            qemu::Device cpu_dev = get_qemu_dev();
            cpu_dev.set_prop_link("l2vic", m_l2vic->get_qemu_dev());
        }

        if (m_hex_tlb) {
            m_hex_tlb->before_end_of_elaboration();
            qemu::Device cpu_dev = get_qemu_dev();
            cpu_dev.set_prop_link("tlb", m_hex_tlb->get_qemu_dev());
        }

        for (size_t i = 0; i < m_hvx_contexts.size(); ++i) {
            m_hvx_contexts[i]->before_end_of_elaboration();
            get_qemu_dev().set_prop_link("hvx-context[" + std::to_string(i) + "]", m_hvx_contexts[i]->get_qemu_dev());
        }

        if (m_hmx_context) {
            m_hmx_context->before_end_of_elaboration();
            get_qemu_dev().set_prop_link("hmx-context", m_hmx_context->get_qemu_dev());
        }
    }

    qemu::CpuHexagon get_cpu_hexagon() const { return qemu::CpuHexagon(m_cpu); }

    void end_of_elaboration() override
    {
        QemuCpu::end_of_elaboration();

        get_cpu_hexagon().register_reset();

        for (int i = 0; i < irq_in.size(); ++i) {
            irq_in[i].init(m_dev, i);
        }
    }

public:
    cci::cci_param<uint64_t> p_cfgbase;
    cci::cci_param<bool> p_vp_mode;
    cci::cci_param<bool> p_semihosting;
    cci::cci_param<bool> p_start_powered_off;
    cci::cci_param<std::string> p_dsp_arch;
    cci::cci_param<uint32_t> p_htid;
    cci::cci_param<uint32_t> p_dma_version;
    cci::cci_param<bool> p_isdben_trusted;
    cci::cci_param<bool> p_isdben_secure;
};

extern "C" void module_register();
