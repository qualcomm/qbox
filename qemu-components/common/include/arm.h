/*
 * This file is part of libqbox
 * Copyright (c) 2022-2023 Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: GreenSocs 2020
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include "cpu.h"

class QemuCpuArm : public QemuCpu
{
protected:
    void init_secure_memory(bool has_el3)
    {
        if (p_has_secure_memory.get_value() && has_el3) {
            secure_mem.init(m_dev, "secure-memory");
        }
    }

    static uint64_t cluster_id_from_mp_affinity(uint64_t mp_affinity)
    {
        constexpr uint64_t MPIDR_MT_MASK = 1ULL << 24;
        constexpr uint64_t AFF3_AFF2_MASK = 0xff00ff0000ULL;
        constexpr uint64_t AFF3_AFF2_AFF1_MASK = 0xff00ffff00ULL;
        return (mp_affinity & MPIDR_MT_MASK) ? (mp_affinity & AFF3_AFF2_MASK) : (mp_affinity & AFF3_AFF2_AFF1_MASK);
    }

    template <typename CpuT>
    unsigned int resolve_cluster_core_count(const CpuT& self)
    {
        if (!self.p_core_count.is_default_value() || self.p_core_count.is_preset_value()) {
            if (self.p_core_count == 0) {
                SCP_FATAL(()) << "core_count must be >= 1";
            }
            return self.p_core_count;
        }

        auto effective_affinity = [](const CpuT& c, size_t idx) -> uint64_t {
            if (!c.p_mp_affinity.is_default_value() || c.p_mp_affinity.is_preset_value()) {
                return c.p_mp_affinity.get_value();
            }
            constexpr size_t ARM_DEFAULT_CLUSTER_SIZE = 8;
            return ((idx / ARM_DEFAULT_CLUSTER_SIZE) << 8) | (idx % ARM_DEFAULT_CLUSTER_SIZE);
        };

        size_t cpu_idx = 0;
        uint64_t self_cluster = 0;
        bool found_self = false;
        m_inst.for_each_device([&](QemuDeviceBaseIF* dev) {
            if (dynamic_cast<const QemuCpu*>(dev) == nullptr) {
                return;
            }
            if (dev == &self) {
                self_cluster = cluster_id_from_mp_affinity(effective_affinity(self, cpu_idx));
                found_self = true;
            }
            ++cpu_idx;
        });
        if (!found_self) {
            return 1;
        }

        unsigned int count = 0;
        cpu_idx = 0;
        m_inst.for_each_device([&](QemuDeviceBaseIF* dev) {
            if (dynamic_cast<const QemuCpu*>(dev) == nullptr) {
                return;
            }
            if (const auto* peer = dynamic_cast<const CpuT*>(dev)) {
                if (cluster_id_from_mp_affinity(effective_affinity(*peer, cpu_idx)) == self_cluster) {
                    ++count;
                }
            }
            ++cpu_idx;
        });
        return count > 0 ? count : 1;
    }

public:
    static constexpr qemu::Target ARCH = qemu::Target::AARCH64;

    cci::cci_param<bool> p_has_secure_memory;
    QemuInitiatorSocket<> secure_mem;
    TargetSignalSocket<bool> power_on;

    QemuCpuArm(const sc_core::sc_module_name& name, QemuInstance& inst, const std::string& type_name,
               const char* cpu_type = nullptr)
        : QemuCpu(name, inst, type_name, cpu_type)
        , p_has_secure_memory("has_secure_memory", false, "Use a separate QEMU secure-memory address space")
        , secure_mem("secure_mem", *this, inst)
        , power_on("power_on")
    {
        auto poweroncb = std::bind(&QemuCpuArm::power_on_cb, this, std::placeholders::_1);
        power_on.register_value_changed_cb(poweroncb);
    }

    /// @returns a new `CpuAarch64` wrapper around `m_cpu`. While this looks like
    /// a copy, it behaves like a downcast. The underlying qemu object reference
    /// count is incremented and decremented correctly by the destructor.
    qemu::CpuAarch64 get_cpu_aarch64() const { return qemu::CpuAarch64(m_cpu); }

    void end_of_elaboration() override
    {
        QemuCpu::end_of_elaboration();

        // This is needed for KVM otherwise the GIC won't reset properly when a system reset is requested
        get_cpu_aarch64().register_reset();
    }

    void start_of_simulation() override
    {
        // According to qemu/hw/arm/virt.c:
        // virt_cpu_post_init() must be called after the CPUs have been realized
        // and the GIC has been created.
        // I am not sure if this the right place where to call it. I wonder if a
        // `before_start_of_simulation` stage would be a better place for this.
        // It MUST be called before `QemuCpu::start_of_simulation()`.
        get_cpu_aarch64().post_init();

        QemuCpu::start_of_simulation();
    }

private:
    void power_on_cb(const bool& val)
    {
        int ret;
        auto arm_cpu = get_cpu_aarch64();

        m_inst.get().lock_iothread();

        if (val) {
            SCP_INFO(()) << "Power ON request for CPU";
            ret = arm_cpu.arm_set_cpu_on_and_reset();
        } else {
            SCP_INFO(()) << "Power OFF request for CPU";
            ret = arm_cpu.arm_set_cpu_off();
        }

        m_inst.get().unlock_iothread();
        m_qemu_kick_ev.async_notify();

        switch (ret) {
        case 0: // QEMU_ARM_POWERCTL_RET_SUCCESS
            SCP_INFO(()) << "arm power control success: CPU Power " << (val ? "ON" : "OFF");
            break;
        case -2: // QEMU_ARM_POWERCTL_INVALID_PARAM
            SCP_WARN(()) << "arm power control failed: Invalid Parameters (CPU not found)";
            break;
        case -3: // QEMU_ARM_POWERCTL_IS_OFF — arm_set_cpu_off only
            SCP_WARN(()) << "arm_set_cpu_off failed: CPU Already OFF";
            break;
        case -4: // QEMU_ARM_POWERCTL_ALREADY_ON — arm_set_cpu_on_and_reset only
            SCP_WARN(()) << "arm_set_cpu_on_and_reset failed: CPU Already ON";
            break;
        case -5: // QEMU_ARM_POWERCTL_ON_PENDING — arm_set_cpu_on_and_reset only
            SCP_WARN(()) << "arm_set_cpu_on_and_reset failed: CPU Power ON is pending";
            break;
        default:
            SCP_FATAL(()) << "arm power control: unexpected return code " << ret;
            __builtin_unreachable();
        }
    }
};
