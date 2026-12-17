/*
 * Copyright (c) 2026 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef REG_MODEL_MAKER_TEST_BENCH_H
#define REG_MODEL_MAKER_TEST_BENCH_H

#include <cstdint>
#include <string>
#include <vector>

#include <systemc>
#include <tlm>
#include <cci_configuration>

#include <reg_model_maker/reg_model_maker.h>
#include <registers.h>
#include <tests/initiator-tester.h>
#include <tests/test-bench.h>

/*
 * Memory map of the model the test bench builds from a (synthetic) register model archive. Offsets are relative to
 * the start of the model, like the ones the model generator emits.
 *
 *   0x000  CTRL      u32      image value, no reset_value
 *   0x004  ID        u32      image value, overridden by reset_value
 *   0x008  SCRATCH   u32      image value, no reset_value
 *   0x010  COUNTERS  4 x u32  bank, image value, overridden by reset_value
 *   0x020  WIDE      u64      image value, overridden by reset_value
 *   0x030  (no register, plain backing memory)
 *   0x100  sub-module "blk"
 *     +0x0 BLK_CTRL u32      image value, no reset_value
 *     +0x4 BLK_CFG  u32      image value, overridden by reset_value
 *   0x300  SRAM      0x100 bytes of RAM
 */
namespace rmm_test {
constexpr uint64_t MODULE_ADDR = 0x40000; // where the model sits in the (imaginary) SoC
constexpr uint64_t MODULE_SIZE = 0x400;

constexpr uint64_t CTRL_OFF = 0x000;
constexpr uint64_t ID_OFF = 0x004;
constexpr uint64_t SCRATCH_OFF = 0x008;
constexpr uint64_t COUNTERS_OFF = 0x010;
constexpr uint64_t COUNTERS_LEN = 4;
constexpr uint64_t COUNTERS_STRIDE = 4;
constexpr uint64_t WIDE_OFF = 0x020;
constexpr uint64_t RAW_OFF = 0x030;

constexpr uint64_t BLK_OFF = 0x100;
constexpr uint64_t BLK_SIZE = 0x100;
constexpr uint64_t BLK_CTRL_OFF = 0x0; // relative to BLK_OFF
constexpr uint64_t BLK_CFG_OFF = 0x4;  // relative to BLK_OFF

constexpr uint64_t SRAM_OFF = 0x300;
constexpr uint64_t SRAM_SIZE = 0x100;

// What the reset image (the .bin file in the archive) holds.
constexpr uint32_t CTRL_IMAGE = 0x000000A5;
constexpr uint32_t ID_IMAGE = 0x11111111;
constexpr uint32_t SCRATCH_IMAGE = 0x5C5C5C5C;
constexpr uint32_t COUNTERS_IMAGE = 0xAAAAAAAA;
constexpr uint64_t WIDE_IMAGE = 0;
constexpr uint32_t RAW_IMAGE = 0xFEEDF00D;
constexpr uint32_t BLK_CTRL_IMAGE = 0xB10CB10C;
constexpr uint32_t BLK_CFG_IMAGE = 0;

// What the reset_value CCI parameters (see sc_main()) say.
constexpr uint32_t ID_RESET_VALUE = 0xCAFE0001;
constexpr uint32_t COUNTERS_RESET_VALUE[COUNTERS_LEN] = { 1, 2, 3, 4 };
constexpr uint64_t WIDE_RESET_VALUE = 0x1122334455667788ULL;
constexpr uint32_t BLK_CFG_RESET_VALUE = 0x00C0FFEE;

constexpr uint64_t NUM_BOUND_REGS = 7;
} // namespace rmm_test

class RegModelMakerTestBench : public TestBench
{
public:
    SCP_LOGGER();

protected:
    std::vector<uint8_t> m_archive_data; // the zip archive lives in memory, and has to outlive m_jza
    cci::cci_broker_handle m_broker;
    gs::json_zip_archive m_jza;
    bool m_loaded_ok;
    gs::json_module M;
    InitiatorTester m_initiator;

    gs::gs_register<uint32_t> CTRL;
    gs::gs_register<uint32_t> ID;
    gs::gs_register<uint32_t> SCRATCH;
    gs::gs_register<gs::gs_bank_of<uint32_t>> COUNTERS;
    gs::gs_register<uint64_t> WIDE;
    gs::gs_register<uint32_t> BLK_CTRL;
    gs::gs_register<uint32_t> BLK_CFG;

    template <class T>
    T read(uint64_t addr)
    {
        T value = 0;
        EXPECT_EQ(m_initiator.do_read(addr, value), tlm::TLM_OK_RESPONSE) << "read at 0x" << std::hex << addr;
        return value;
    }

    template <class T>
    void write(uint64_t addr, T value)
    {
        EXPECT_EQ(m_initiator.do_write(addr, value), tlm::TLM_OK_RESPONSE) << "write at 0x" << std::hex << addr;
    }

    // CCI value that json_read_cci() (or bind_reg()) gave to `param`, relative to the model.
    uint64_t model_param_u64(const std::string& param);

public:
    RegModelMakerTestBench(const sc_core::sc_module_name& n);
    virtual ~RegModelMakerTestBench() {}
};

#endif
