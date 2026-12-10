/*
 * Copyright (c) 2026 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "reg_model_maker-bench.h"

#include <cstring>
#include <utility>

#include <zip.h>

#include <cciutils.h>
#include <scp/report.h>

using namespace rmm_test;

namespace {

// What the model generator would emit for this model, minus the register descriptions: the C++ side only looks at
// where modules, memories and the reset image are, the registers themselves are declared in the bench.
const char* const MODEL_JSON = R"({
    "INST_HIER": "soc.rmm_test",
    "NAME": "rmm_test",
    "ADDRESS": "0x40000",
    "SIZE": "0x400",
    "OFFSET": "0x0",
    "MEMORY": [
        { "NAME": "SRAM", "OFFSET": "0x300", "SIZE": "0x100" }
    ],
    "MODULES": [
        {
            "INST_HIER": "soc.rmm_test.blk",
            "NAME": "blk",
            "ADDRESS": "0x40100",
            "SIZE": "0x100",
            "OFFSET": "0x100",
            "REGISTERS": []
        }
    ],
    "REGISTERS": []
})";

constexpr size_t IMAGE_SIZE = 0x200; // smaller than the model: the rest of the backing memory is not initialised

void put32(std::vector<uint8_t>& image, uint64_t offset, uint32_t value) { memcpy(&image.at(offset), &value, 4); }
void put64(std::vector<uint8_t>& image, uint64_t offset, uint64_t value) { memcpy(&image.at(offset), &value, 8); }

// The reset image of the registers: the contents of the backing memory at (re)set.
std::vector<uint8_t> make_reset_image()
{
    std::vector<uint8_t> image(IMAGE_SIZE, 0);
    put32(image, CTRL_OFF, CTRL_IMAGE);
    put32(image, ID_OFF, ID_IMAGE);
    put32(image, SCRATCH_OFF, SCRATCH_IMAGE);
    for (uint64_t i = 0; i < COUNTERS_LEN; i++) put32(image, COUNTERS_OFF + i * COUNTERS_STRIDE, COUNTERS_IMAGE);
    put64(image, WIDE_OFF, WIDE_IMAGE);
    put32(image, RAW_OFF, RAW_IMAGE);
    put32(image, BLK_OFF + BLK_CTRL_OFF, BLK_CTRL_IMAGE);
    put32(image, BLK_OFF + BLK_CFG_OFF, BLK_CFG_IMAGE);
    return image;
}

// A model archive is a zip with a .json (model description) and a .bin (reset image). Build one in memory.
std::vector<uint8_t> make_model_archive()
{
    const std::string json(MODEL_JSON);
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> files = {
        { "rmm_test.json", std::vector<uint8_t>(json.begin(), json.end()) },
        { "rmm_test.bin", make_reset_image() },
    };

    zip_error_t error;
    zip_error_init(&error);
    zip_source_t* out = zip_source_buffer_create(nullptr, 0, 0, &error);
    if (!out) SCP_FATAL("reg_model_maker-tests") << "Can't create zip source: " << zip_error_strerror(&error);
    zip_source_keep(out); // zip_close() would free it, and we still have to read the archive back

    zip_t* archive = zip_open_from_source(out, ZIP_TRUNCATE, &error);
    if (!archive) SCP_FATAL("reg_model_maker-tests") << "Can't create zip archive: " << zip_error_strerror(&error);

    for (const auto& file : files) {
        // the data is only read by zip_close(), `files` is alive until then
        zip_source_t* data = zip_source_buffer(archive, file.second.data(), file.second.size(), 0);
        if (!data || zip_file_add(archive, file.first.c_str(), data, ZIP_FL_ENC_UTF_8) < 0) {
            SCP_FATAL("reg_model_maker-tests") << "Can't add " << file.first << ": " << zip_strerror(archive);
        }
    }
    if (zip_close(archive) < 0) {
        SCP_FATAL("reg_model_maker-tests") << "Can't write zip archive: " << zip_strerror(archive);
    }

    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_source_stat(out, &stat) < 0 || !(stat.valid & ZIP_STAT_SIZE) || zip_source_open(out) < 0) {
        SCP_FATAL("reg_model_maker-tests") << "Can't read back zip archive";
    }
    std::vector<uint8_t> bytes(stat.size);
    if (zip_source_read(out, bytes.data(), bytes.size()) != static_cast<zip_int64_t>(bytes.size())) {
        SCP_FATAL("reg_model_maker-tests") << "Can't read back zip archive";
    }
    zip_source_close(out);
    zip_source_free(out);
    zip_error_fini(&error);
    return bytes;
}

} // namespace

RegModelMakerTestBench::RegModelMakerTestBench(const sc_core::sc_module_name& n)
    : TestBench(n)
    , m_archive_data(make_model_archive())
    , m_broker(cci::cci_get_broker())
    , m_jza(gs::zip_open_from_memory(m_archive_data.data(), m_archive_data.size()))
    // same as a generated model: the CCI parameters are all there before the model, and its sub-components, are built
    , m_loaded_ok(m_jza.json_read_cci(m_broker, std::string(name()) + ".rmm_test"))
    , M("rmm_test", m_jza)
    , m_initiator("initiator")
    , CTRL("CTRL", "rmm_test.CTRL", CTRL_OFF, 1)
    , ID("ID", "rmm_test.ID", ID_OFF, 1)
    , SCRATCH("SCRATCH", "rmm_test.SCRATCH", SCRATCH_OFF, 1)
    , COUNTERS("COUNTERS", "rmm_test.COUNTERS", COUNTERS_OFF, COUNTERS_LEN, COUNTERS_STRIDE)
    , WIDE("WIDE", "rmm_test.WIDE", WIDE_OFF, 1)
    , BLK_CTRL("BLK_CTRL", "rmm_test.blk.BLK_CTRL", BLK_CTRL_OFF, 1)
    , BLK_CFG("BLK_CFG", "rmm_test.blk.BLK_CFG", BLK_CFG_OFF, 1)
{
    sc_assert(m_loaded_ok);

    m_initiator.socket.bind(M.target_socket);

    M.bind_reg(CTRL);
    M.bind_reg(ID);
    M.bind_reg(SCRATCH);
    M.bind_reg(COUNTERS);
    M.bind_reg(WIDE);
    M.bind_reg(BLK_CTRL);
    M.bind_reg(BLK_CFG);
    M.log_end_of_binding_msg("RegModelMakerTestBench");
}

uint64_t RegModelMakerTestBench::model_param_u64(const std::string& param)
{
    const std::string full_name = std::string(M.name()) + "." + param;

    cci::cci_param_handle handle = m_broker.get_param_handle(full_name);
    if (handle.is_valid()) return handle.get_cci_value().get_uint64();

    // not (yet) a parameter of anything, but the model maker has set it up for whoever is going to create it
    EXPECT_TRUE(m_broker.has_preset_value(full_name)) << full_name;
    return m_broker.get_preset_cci_value(full_name).get_uint64();
}

/*
 * What the model maker does when the model is made: it sets up the CCI parameters from the description, builds the
 * sub-modules and memories, and puts the registers where the description says.
 */
TEST_BENCH(RegModelMakerTestBench, test_reg_model_maker_registers)
{
    SCP_DEBUG(()) << "**************** the archive is read ****************";
    ASSERT_TRUE(m_loaded_ok);
    ASSERT_EQ(m_jza.get_json_topname(), "rmm_test");
    ASSERT_EQ(m_jza.get_base_address(), MODULE_ADDR);
    ASSERT_EQ(M.get_num_of_bound_regs(), NUM_BOUND_REGS);

    SCP_DEBUG(()) << "**************** the CCI parameters are set ****************";
    ASSERT_EQ(model_param_u64("target_socket.address"), MODULE_ADDR);
    ASSERT_EQ(model_param_u64("target_socket.size"), MODULE_SIZE);
    ASSERT_EQ(model_param_u64("blk.target_socket.address"), MODULE_ADDR + BLK_OFF);
    ASSERT_EQ(model_param_u64("blk.target_socket.size"), BLK_SIZE);
    ASSERT_EQ(model_param_u64("SRAM.target_socket.address"), SRAM_OFF);
    ASSERT_EQ(model_param_u64("SRAM.target_socket.size"), SRAM_SIZE);
    // registers and their backing memory cover the whole model
    ASSERT_EQ(model_param_u64("reg_router.target_socket.address"), 0UL);
    ASSERT_EQ(model_param_u64("reg_router.target_socket.size"), MODULE_SIZE);
    ASSERT_EQ(model_param_u64("reg_memory.target_socket.size"), MODULE_SIZE);

    SCP_DEBUG(()) << "**************** registers are put at the offset of their module ****************";
    ASSERT_EQ(model_param_u64("CTRL.target_socket.address"), CTRL_OFF);
    ASSERT_EQ(model_param_u64("COUNTERS.target_socket.address"), COUNTERS_OFF);
    ASSERT_EQ(model_param_u64("blk.BLK_CTRL.target_socket.address"), BLK_OFF + BLK_CTRL_OFF);
    ASSERT_EQ(model_param_u64("blk.BLK_CFG.target_socket.address"), BLK_OFF + BLK_CFG_OFF);

    SCP_DEBUG(()) << "**************** registers hold the reset image, unless they have a reset_value ****************";
    ASSERT_EQ(read<uint32_t>(CTRL_OFF), CTRL_IMAGE);
    ASSERT_EQ(static_cast<uint32_t>(CTRL), CTRL_IMAGE);
    ASSERT_EQ(read<uint32_t>(SCRATCH_OFF), SCRATCH_IMAGE);
    ASSERT_EQ(read<uint32_t>(BLK_OFF + BLK_CTRL_OFF), BLK_CTRL_IMAGE);
    ASSERT_EQ(static_cast<uint32_t>(BLK_CTRL), BLK_CTRL_IMAGE);
    ASSERT_FALSE(CTRL.has_reset_value());
    ASSERT_FALSE(SCRATCH.has_reset_value());
    ASSERT_FALSE(BLK_CTRL.has_reset_value());

    ASSERT_TRUE(ID.has_reset_value());
    ASSERT_EQ(read<uint32_t>(ID_OFF), ID_RESET_VALUE);
    ASSERT_EQ(static_cast<uint32_t>(ID), ID_RESET_VALUE);
    ASSERT_TRUE(COUNTERS.has_reset_value());
    for (uint64_t i = 0; i < COUNTERS_LEN; i++) {
        ASSERT_EQ(read<uint32_t>(COUNTERS_OFF + i * COUNTERS_STRIDE), COUNTERS_RESET_VALUE[i]);
        ASSERT_EQ(static_cast<uint32_t>(COUNTERS[i]), COUNTERS_RESET_VALUE[i]);
    }
    ASSERT_TRUE(WIDE.has_reset_value());
    ASSERT_EQ(read<uint64_t>(WIDE_OFF), WIDE_RESET_VALUE);
    ASSERT_TRUE(BLK_CFG.has_reset_value());
    ASSERT_EQ(read<uint32_t>(BLK_OFF + BLK_CFG_OFF), BLK_CFG_RESET_VALUE);
    ASSERT_EQ(static_cast<uint32_t>(BLK_CFG), BLK_CFG_RESET_VALUE);

    SCP_DEBUG(()) << "**************** what is not a register is plain backing memory ****************";
    ASSERT_EQ(read<uint32_t>(RAW_OFF), RAW_IMAGE);
    write<uint32_t>(RAW_OFF, 0x01020304);
    ASSERT_EQ(read<uint32_t>(RAW_OFF), 0x01020304UL);

    SCP_DEBUG(()) << "**************** a write over the bus lands in the register ****************";
    write<uint32_t>(CTRL_OFF, 0x12345678);
    ASSERT_EQ(static_cast<uint32_t>(CTRL), 0x12345678UL);
    write<uint32_t>(COUNTERS_OFF + 2 * COUNTERS_STRIDE, 0xABCD);
    ASSERT_EQ(static_cast<uint32_t>(COUNTERS[2]), 0xABCDUL);
    ASSERT_EQ(static_cast<uint32_t>(COUNTERS[1]), COUNTERS_RESET_VALUE[1]);
    write<uint64_t>(WIDE_OFF, 0x0102030405060708ULL);
    ASSERT_EQ(static_cast<uint64_t>(WIDE), 0x0102030405060708ULL);
    write<uint32_t>(BLK_OFF + BLK_CTRL_OFF, 0x9999);
    ASSERT_EQ(static_cast<uint32_t>(BLK_CTRL), 0x9999UL);
    // BLK_CFG sits right next to it
    ASSERT_EQ(static_cast<uint32_t>(BLK_CFG), BLK_CFG_RESET_VALUE);

    SCP_DEBUG(()) << "**************** a write to the register is seen over the bus ****************";
    SCRATCH = 0xDEADBEEFUL;
    ASSERT_EQ(read<uint32_t>(SCRATCH_OFF), 0xDEADBEEFUL);
    BLK_CFG = 0x42UL;
    ASSERT_EQ(read<uint32_t>(BLK_OFF + BLK_CFG_OFF), 0x42UL);

    SCP_DEBUG(()) << "**************** memories of the model are RAM ****************";
    write<uint32_t>(SRAM_OFF, 0x600DF00D);
    write<uint32_t>(SRAM_OFF + SRAM_SIZE - 4, 0xBADF00D5);
    ASSERT_EQ(read<uint32_t>(SRAM_OFF), 0x600DF00DUL);
    ASSERT_EQ(read<uint32_t>(SRAM_OFF + SRAM_SIZE - 4), 0xBADF00D5UL);
    // and do not show up in the registers
    ASSERT_EQ(read<uint32_t>(CTRL_OFF), 0x12345678UL);
}

/*
 * A reset of the model puts the registers back to where they started: the reset image is loaded again, and then the
 * registers that have a reset_value get it again, as the image has no idea of it.
 */
TEST_BENCH(RegModelMakerTestBench, test_reg_model_maker_reset)
{
    auto dirty_all = [&]() {
        write<uint32_t>(CTRL_OFF, 0x1111);
        write<uint32_t>(ID_OFF, 0x2222);
        write<uint32_t>(SCRATCH_OFF, 0x3333);
        for (uint64_t i = 0; i < COUNTERS_LEN; i++) write<uint32_t>(COUNTERS_OFF + i * COUNTERS_STRIDE, 0x4440 + i);
        write<uint64_t>(WIDE_OFF, 0x5555);
        write<uint32_t>(RAW_OFF, 0x6666);
        write<uint32_t>(BLK_OFF + BLK_CTRL_OFF, 0x7777);
        write<uint32_t>(BLK_OFF + BLK_CFG_OFF, 0x8888);
    };

    SCP_DEBUG(()) << "**************** starting point ****************";
    ASSERT_EQ(read<uint32_t>(ID_OFF), ID_RESET_VALUE);

    SCP_DEBUG(()) << "**************** nothing happens when the reset is released ****************";
    dirty_all();
    M.reset(false);
    ASSERT_EQ(read<uint32_t>(CTRL_OFF), 0x1111UL);
    ASSERT_EQ(read<uint32_t>(ID_OFF), 0x2222UL);
    ASSERT_EQ(read<uint64_t>(WIDE_OFF), 0x5555ULL);
    ASSERT_EQ(read<uint32_t>(BLK_OFF + BLK_CFG_OFF), 0x8888UL);

    SCP_DEBUG(()) << "**************** the reset image is back ****************";
    M.reset(true);
    ASSERT_EQ(read<uint32_t>(CTRL_OFF), CTRL_IMAGE);
    ASSERT_EQ(static_cast<uint32_t>(CTRL), CTRL_IMAGE);
    ASSERT_EQ(read<uint32_t>(SCRATCH_OFF), SCRATCH_IMAGE);
    ASSERT_EQ(read<uint32_t>(RAW_OFF), RAW_IMAGE);
    ASSERT_EQ(read<uint32_t>(BLK_OFF + BLK_CTRL_OFF), BLK_CTRL_IMAGE);
    ASSERT_EQ(static_cast<uint32_t>(BLK_CTRL), BLK_CTRL_IMAGE);

    SCP_DEBUG(()) << "**************** and so are the reset values, which win over the image ****************";
    ASSERT_EQ(read<uint32_t>(ID_OFF), ID_RESET_VALUE);
    ASSERT_EQ(static_cast<uint32_t>(ID), ID_RESET_VALUE);
    for (uint64_t i = 0; i < COUNTERS_LEN; i++) {
        ASSERT_EQ(read<uint32_t>(COUNTERS_OFF + i * COUNTERS_STRIDE), COUNTERS_RESET_VALUE[i]);
    }
    ASSERT_EQ(read<uint64_t>(WIDE_OFF), WIDE_RESET_VALUE);
    ASSERT_EQ(read<uint32_t>(BLK_OFF + BLK_CFG_OFF), BLK_CFG_RESET_VALUE);
    ASSERT_EQ(static_cast<uint32_t>(BLK_CFG), BLK_CFG_RESET_VALUE);

    SCP_DEBUG(()) << "**************** it works every time ****************";
    dirty_all();
    M.reset(true);
    ASSERT_EQ(read<uint32_t>(CTRL_OFF), CTRL_IMAGE);
    ASSERT_EQ(read<uint32_t>(ID_OFF), ID_RESET_VALUE);
    ASSERT_EQ(read<uint32_t>(COUNTERS_OFF + 3 * COUNTERS_STRIDE), COUNTERS_RESET_VALUE[3]);
    ASSERT_EQ(read<uint32_t>(BLK_OFF + BLK_CFG_OFF), BLK_CFG_RESET_VALUE);
}

int sc_main(int argc, char* argv[])
{
    scp::LoggingGuard logging_guard(scp::LogConfig()
                                        .fileInfoFrom(sc_core::SC_ERROR)
                                        .logAsync(false)
                                        .logLevel(scp::log::DBGTRACE)
                                        .msgTypeFieldWidth(50));

    // The model maker sets up everything that comes from the model description. What is left to the user is where the
    // model is in its parent's address space (a platform does this), and the value of the registers after reset: a
    // plain number for registers with a single element, and one number per element (<reg>.reset_value.<index>) for
    // the ones with more.
    gs::ConfigurableBroker broker({
        // test_reg_model_maker_registers
        { "test_reg_model_maker_registers.target_socket.address", cci::cci_value(MODULE_ADDR) },
        { "test_reg_model_maker_registers.rmm_test.ID.reset_value", cci::cci_value(ID_RESET_VALUE) },
        { "test_reg_model_maker_registers.rmm_test.COUNTERS.reset_value.0", cci::cci_value(COUNTERS_RESET_VALUE[0]) },
        { "test_reg_model_maker_registers.rmm_test.COUNTERS.reset_value.1", cci::cci_value(COUNTERS_RESET_VALUE[1]) },
        { "test_reg_model_maker_registers.rmm_test.COUNTERS.reset_value.2", cci::cci_value(COUNTERS_RESET_VALUE[2]) },
        { "test_reg_model_maker_registers.rmm_test.COUNTERS.reset_value.3", cci::cci_value(COUNTERS_RESET_VALUE[3]) },
        { "test_reg_model_maker_registers.rmm_test.WIDE.reset_value", cci::cci_value(WIDE_RESET_VALUE) },
        { "test_reg_model_maker_registers.rmm_test.blk.BLK_CFG.reset_value", cci::cci_value(BLK_CFG_RESET_VALUE) },

        // test_reg_model_maker_reset
        { "test_reg_model_maker_reset.target_socket.address", cci::cci_value(MODULE_ADDR) },
        { "test_reg_model_maker_reset.rmm_test.ID.reset_value", cci::cci_value(ID_RESET_VALUE) },
        { "test_reg_model_maker_reset.rmm_test.COUNTERS.reset_value.0", cci::cci_value(COUNTERS_RESET_VALUE[0]) },
        { "test_reg_model_maker_reset.rmm_test.COUNTERS.reset_value.1", cci::cci_value(COUNTERS_RESET_VALUE[1]) },
        { "test_reg_model_maker_reset.rmm_test.COUNTERS.reset_value.2", cci::cci_value(COUNTERS_RESET_VALUE[2]) },
        { "test_reg_model_maker_reset.rmm_test.COUNTERS.reset_value.3", cci::cci_value(COUNTERS_RESET_VALUE[3]) },
        { "test_reg_model_maker_reset.rmm_test.WIDE.reset_value", cci::cci_value(WIDE_RESET_VALUE) },
        { "test_reg_model_maker_reset.rmm_test.blk.BLK_CFG.reset_value", cci::cci_value(BLK_CFG_RESET_VALUE) },
    });

    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
