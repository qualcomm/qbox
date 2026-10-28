/*
 * Copyright (c) 2026 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <ports/multiinitiator-signal-socket.h>

#include "test/cpu.h"
#include "test/tester/mmio.h"
#include "cortex-a53.h"

/* this test reproduces this scenario:
 *
 * 1. a firmware gets loaded and all cpus have the reset socket set before starting simulation
 * 2. an SC thread will:
 *      - wait a bit
 *      - check the firmare did not start (no write have been done)
 *      - release the reset socket
 * 3. meanwhile, the firmware:
 *      - does not do anything until reset is unset
 *      - when reset is released, it performs the MMIO writes then executes WFI
 * 4. once all writes are visible, the simulation ends through starvation
 *
 * this kind of situation can happen if a system is responsible for un-resetting another system when an event occur.
 */

class CpuResetOnStartTest : public CpuArmTestBench<cpu_arm_cortexA53, CpuTesterMmio>
{
    static constexpr int NUM_WRITES = 10;
    MultiInitiatorSignalSocket<bool> m_reset;
    gs::async_event m_aev;
    std::vector<int> m_writes;
    bool m_released = false;

public:
    CpuResetOnStartTest(const sc_core::sc_module_name& n)
        : CpuArmTestBench<cpu_arm_cortexA53, CpuTesterMmio>(n), m_reset("reset"), m_aev("end"), m_writes(p_num_cpu, 0)
    {
        m_aev.async_attach_suspending();
        load_firmware_binary(FIRMWARE_BIN_PATH, MEM_ADDR,
                             { static_cast<uint64_t>(CpuTesterMmio::MMIO_ADDR), static_cast<uint64_t>(NUM_WRITES) });
        for (auto& cpu : m_cpus) {
            cpu.p_start_powered_off = false;
            m_reset.bind(cpu.reset);
            cpu.reset->write(true);
        }
        SC_THREAD(release_reset);
    }

    void release_reset()
    {
        // make sure the firmware did not run yet
        wait(1, sc_core::SC_MS);
        for (int writes : m_writes) TEST_ASSERT(writes == 0);

        // release reset
        m_released = true;
        m_reset.async_write_vector({ false });
    }

    void mmio_write(int id, uint64_t addr, uint64_t data, size_t len) override
    {
        TEST_ASSERT(m_released);
        TEST_ASSERT(sc_core::sc_time_stamp() >= sc_core::sc_time(1, sc_core::SC_MS));

        const auto cpuid = addr >> 3;
        TEST_ASSERT(cpuid < m_writes.size());
        TEST_ASSERT(data == m_writes[cpuid]);
        ++m_writes[cpuid];

        for (int writes : m_writes) {
            if (writes < NUM_WRITES) return;
        }

        // wfi will let the quantum keep end through starvation
        m_aev.async_detach_suspending();
    }

    void end_of_simulation() override
    {
        CpuArmTestBench<cpu_arm_cortexA53, CpuTesterMmio>::end_of_simulation();
        TEST_ASSERT(m_released);
        for (int writes : m_writes) TEST_ASSERT(writes == NUM_WRITES);
    }
};

int sc_main(int argc, char* argv[]) { return run_testbench<CpuResetOnStartTest>(argc, argv); }
