/*
 * This file is part of libqbox
 * Copyright (c) 2022-2023 Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: GreenSocs 2022
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <vector>
#include <cstdint>

#include <cci_configuration>

#include <libqemu-cxx/target/riscv.h>
#include <module_factory_registery.h>

#include <ports/target.h>
#include <ports/qemu-initiator-signal-socket.h>
#include <device.h>

class riscv_aclint_mtimer : public QemuDevice
{
    using ResetHandler = void (*)(void*);
    using ResetRegister = void (*)(ResetHandler, void*);
    using ResetUnregister = void (*)(ResetHandler, void*);
    ResetUnregister m_unregister_reset = nullptr;
    unsigned int m_reset_num_harts = 0;
    uint64_t m_reset_compare_base = 0;
    uint64_t m_reset_compare_value = UINT64_MAX;

    static void reset_compare_image(void* opaque)
    {
        static_cast<riscv_aclint_mtimer*>(opaque)->restore_compare_image();
    }

    void restore_compare_image()
    {
        auto region = qemu::SysBusDevice(m_dev).mmio_get_region(0);
        qemu::MemoryRegion::MemTxAttrs attrs{};
        for (unsigned int hart = 0; hart < m_reset_num_harts; ++hart) {
            auto status = region.dispatch_write(m_reset_compare_base + uint64_t(hart) * 8,
                                                m_reset_compare_value, 8, attrs);
            if (status != qemu::MemoryRegionOps::MemTxOK) {
                SCP_FATAL(()) << "Could not restore ACLINT compare reset image for hart " << hart;
            }
        }
    }

public:
    cci::cci_param<uint32_t> p_hartid_base;
    cci::cci_param<unsigned int> p_num_harts;
    cci::cci_param<uint64_t> p_timecmp_base;
    cci::cci_param<uint64_t> p_time_base;
    cci::cci_param<uint64_t> p_aperture_size;
    cci::cci_param<uint32_t> p_timebase_freq;
    cci::cci_param<bool> p_provide_rdtime;
    cci::cci_param<bool> p_reset_timecmp_configured;
    cci::cci_param<uint64_t> p_reset_timecmp;

    QemuTargetSocket<> socket;
    sc_core::sc_vector<QemuInitiatorSignalSocket> timer_irq;

    riscv_aclint_mtimer(const sc_core::sc_module_name& name, sc_core::sc_object* o)
        : riscv_aclint_mtimer(name, *(dynamic_cast<QemuInstance*>(o)))
    {
    }
    riscv_aclint_mtimer(sc_core::sc_module_name nm, QemuInstance& inst)
        : QemuDevice(nm, inst, "riscv.aclint.mtimer")
        , p_hartid_base("hartid_base", 0, "Base hart ID for this ACLINT MTimer")
        , p_num_harts("num_harts", 1, "Number of HARTS this CLINT is connected to")
        , p_timecmp_base("timecmp_base", 0, "Base address for the TIMECMP registers")
        , p_time_base("time_base", 0, "Base address for the TIME registers")
        , p_aperture_size("aperture_size", 0, "Size of the whole CLINT address space")
        , p_timebase_freq("timebase_freq", 10000000, "")
        , p_provide_rdtime("provide_rdtime", false,
                           "If true, provide the CPU with "
                           "a rdtime register")
        , p_reset_timecmp_configured("reset_timecmp_configured", false,
                                    "Restore the board-defined compare image on system reset")
        , p_reset_timecmp("reset_timecmp", UINT64_MAX, "Board-defined MTIMECMP reset value")
        , socket("mem", inst)
        , timer_irq("timer_irq")
    {
        if (p_num_harts == 0) {
            SCP_FATAL(()) << "num_harts should be >= 1";
        }
        // Initialize timer_irq vector with the correct size based on p_num_harts.
        timer_irq.init(p_num_harts, [](const char* n, size_t i) { return new QemuInitiatorSignalSocket(n); });

        if (timer_irq.size() != p_num_harts) {
            SCP_WARN(()) << "Timer IRQ size mismatch: timer_irq.size()=" << timer_irq.size()
                         << " != p_num_harts=" << (unsigned int)p_num_harts;
        }
    }

    ~riscv_aclint_mtimer() override
    {
        if (m_unregister_reset) {
            auto lock = qemu::IothreadLockGuard::acquire_if_unlocked(m_inst.get());
            m_unregister_reset(reset_compare_image, this);
        }
    }

    void before_end_of_elaboration() override
    {
        QemuDevice::before_end_of_elaboration();

        m_dev.set_prop_int("hartid-base", p_hartid_base);
        m_dev.set_prop_int("num-harts", p_num_harts);
        m_dev.set_prop_int("timecmp-base", p_timecmp_base);
        m_dev.set_prop_int("time-base", p_time_base);
        m_dev.set_prop_int("aperture-size", p_aperture_size);
        m_dev.set_prop_int("timebase-freq", p_timebase_freq);
        m_dev.set_prop_bool("provide-rdtime", p_provide_rdtime);
    }

    void end_of_elaboration() override
    {
        QemuDevice::set_sysbus_as_parent_bus();
        QemuDevice::end_of_elaboration();

        qemu::SysBusDevice sbd(get_qemu_dev());
        socket.init(qemu::SysBusDevice(m_dev), 0);

        // Initialize timer interrupt outputs for all harts (GPIO outputs)
        for (unsigned int i = 0; i < p_num_harts; i++) {
            timer_irq[i].init(m_dev, i);
        }

        if (p_reset_timecmp_configured.get_value() && !m_unregister_reset) {
            auto register_reset = reinterpret_cast<ResetRegister>(
                m_inst.get().get_backend_symbol("qemu_register_reset"));
            auto unregister_reset = reinterpret_cast<ResetUnregister>(
                m_inst.get().get_backend_symbol("qemu_unregister_reset"));
            // Reset callbacks run on QEMU's thread, without reading mutable CCI state.
            m_reset_num_harts = p_num_harts.get_value();
            m_reset_compare_base = p_timecmp_base.get_value();
            m_reset_compare_value = p_reset_timecmp.get_value();
            auto lock = qemu::IothreadLockGuard::acquire_if_unlocked(m_inst.get());
            register_reset(reset_compare_image, this);
            m_unregister_reset = unregister_reset;
        }

        // Timer IRQ GPIO outputs are now ready for connection
        SCP_INFO(SCMOD) << "Timer IRQ GPIO outputs ready for connection";
    }
};

extern "C" void module_register();
