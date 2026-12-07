/*
 * Copyright (c) 2026 Xudong Zhang. All rights reserved.
 *
 * This file is part of libqbox
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <algorithm>
#include <vector>

#include "test/cpu.h"
#include "test/tester/mmio.h"

#include "cortex-a53.h"
#include "qemu-instance.h"

class CpuArmCortexA53L2CtlrCoreCountTest : public CpuArmTestBench<cpu_arm_cortexA53, CpuTesterMmio>
{
protected:
    std::vector<bool> m_seen;
    std::vector<uint64_t> m_expected;
    gs::async_event m_aev;

public:
    CpuArmCortexA53L2CtlrCoreCountTest(const sc_core::sc_module_name& n)
        : CpuArmTestBench<cpu_arm_cortexA53, CpuTesterMmio>(n)
        , m_seen(p_num_cpu, false)
        , m_expected(p_num_cpu, 0)
        , m_aev("aev")
    {
        const int inst_a_cpus = (p_num_cpu + 1) / 2;
        for (int i = 0; i < p_num_cpu; i++) {
            auto& cpu = m_cpus[i];
            if ((i % 2) == 0) {
                if (p_num_cpu == 32 && i < 4) {
                    cpu.p_mp_affinity = (1U << 8) | static_cast<unsigned int>(i);
                    m_expected[i] = 1;
                } else {
                    const int cluster0_cores = (p_num_cpu == 32) ? (inst_a_cpus - 2) : inst_a_cpus;
                    m_expected[i] = static_cast<uint64_t>(std::min(cluster0_cores - 1, 3));
                }
            } else {
                cpu.p_core_count = p_num_cpu;
                m_expected[i] = static_cast<uint64_t>(std::min<int>(p_num_cpu - 1, 3));
            }
        }
        m_aev.async_attach_suspending();
        load_firmware_binary(FIRMWARE_BIN_PATH, MEM_ADDR, { static_cast<uint64_t>(CpuTesterMmio::MMIO_ADDR) });
    }

    ~CpuArmCortexA53L2CtlrCoreCountTest() override = default;

    void mmio_write(int id, uint64_t addr, uint64_t data, size_t len) override
    {
        int cpuid = addr >> 3;

        TEST_ASSERT(cpuid >= 0 && cpuid < p_num_cpu);
        TEST_ASSERT(!m_seen[cpuid]);
        TEST_ASSERT(data == m_expected[cpuid]);

        m_seen[cpuid] = true;
        for (int i = 0; i < p_num_cpu; i++) {
            if (!m_seen[i]) {
                return;
            }
        }
        m_aev.async_detach_suspending();
    }

    void end_of_simulation() override
    {
        CpuArmTestBench<cpu_arm_cortexA53, CpuTesterMmio>::end_of_simulation();

        for (int i = 0; i < p_num_cpu; i++) {
            TEST_ASSERT(m_seen[i]);
        }
    }
};

int sc_main(int argc, char* argv[]) { return run_testbench<CpuArmCortexA53L2CtlrCoreCountTest>(argc, argv); }
