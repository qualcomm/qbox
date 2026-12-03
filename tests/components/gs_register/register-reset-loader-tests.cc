/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include <reg_model_maker/reg_model_maker.h>
#include <tests/test-bench.h>
#include <tests/initiator-tester.h>
#include <cstring>
#include <zip.h>
#include <argparser.h>
#include <container_builder.h>
#include <ports/multiinitiator-signal-socket.h>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace {

void require(bool ok)
{
    if (!ok) SC_REPORT_FATAL("reset-loader-test", "Cannot construct test archive");
}

std::vector<uint8_t> zip_bytes(const std::map<std::string, std::vector<uint8_t>>& entries)
{
    auto* source = zip_source_buffer_create(nullptr, 0, 0, nullptr);
    zip_source_keep(source);
    auto* archive = zip_open_from_source(source, ZIP_CREATE | ZIP_TRUNCATE, nullptr);
    for (const auto& entry : entries) {
        auto* data = zip_source_buffer(archive, entry.second.data(), entry.second.size(), 0);
        require(zip_file_add(archive, entry.first.c_str(), data, 0) >= 0);
    }
    require(zip_close(archive) == 0);
    zip_stat_t stat;
    require(zip_source_stat(source, &stat) == 0);
    std::vector<uint8_t> result(stat.size);
    require(zip_source_open(source) == 0);
    require(zip_source_read(source, result.data(), result.size()) == static_cast<zip_int64_t>(result.size()));
    zip_source_close(source);
    zip_source_free(source);
    return result;
}

std::vector<uint8_t> image(uint8_t value) { return std::vector<uint8_t>(0x100, value); }

struct ArchiveFile {
    std::string path;
    explicit ArchiveFile(const std::map<std::string, std::vector<uint8_t>>& entries)
    {
        auto pattern = (std::filesystem::temp_directory_path() / "reset-loader-XXXXXX").string();
        const int fd = mkstemp(pattern.data());
        require(fd >= 0);
        close(fd);
        path = pattern;
        const auto bytes = zip_bytes(entries);
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        require(file.good());
    }
    ~ArchiveFile() { std::filesystem::remove(path); }
};

struct Archive {
    std::vector<uint8_t> bytes;
    zip_t* handle;
    explicit Archive(const std::map<std::string, std::vector<uint8_t>>& entries)
        : bytes(zip_bytes(entries))
        , handle(zip_open_from_source(zip_source_buffer_create(bytes.data(), bytes.size(), 0, nullptr), ZIP_RDONLY,
                                      nullptr))
    {
        require(handle != nullptr);
    }
    ~Archive() { zip_close(handle); }
};

class Model : public sc_core::sc_module
{
public:
    gs::json_zip_archive archive;
    bool configured;
    gs::json_module M;
    gs::gs_register<uint32_t> value;
    gs::gs_register<uint32_t> values;
    tlm_utils::multi_passthrough_target_socket<Model> target_socket;
    tlm_utils::multi_passthrough_initiator_socket<Model> reg_mem_initiator;

    Model(sc_core::sc_module_name name, zip_t* zip)
        : sc_core::sc_module(name)
        , archive(zip)
        , configured(archive.json_read_cci(cci::cci_get_broker(), std::string(this->name()) + ".block"))
        , M("block", archive)
        , value("VALUE", "block.VALUE", 0, 1)
        , values("VALUES", "block.VALUES", 0x10, 4)
        , target_socket("target_socket")
        , reg_mem_initiator("reg_mem_initiator")
    {
        M.bind_reg_mem_initiator(reg_mem_initiator);
        M.bind_reg(value);
        M.bind_reg(values);
        target_socket.bind(M.target_socket);
    }
};

// Copy the generated-style address/size/name map without constructing filenames.
void configure_platform_storage(gs::register_reset_loader& m_storage, std::map<uint64_t, unsigned>* m_calls = nullptr)
{
    const gs::register_reset_loader::module_map m_modules = { { 0x100, { 0x100, "first" } },
                                                              { 0x200, { 0x100, "second" } } };
    m_storage.set_module_map(m_modules, [m_calls](uint64_t m_address, const std::string& m_name) {
        if (m_calls) ++(*m_calls)[m_address];
        return gs::register_reset_loader::image_names{ m_name + ".reset.zip", m_name + ".data" };
    });
    require(m_modules.size() == 2);
}

// Same constructor/storage wiring as a generated platform top, instantiated from Lua.
class PlatformTop : public sc_core::sc_module
{
public:
    gs::reg_router<> m_reg_router;
    tlm_utils::multi_passthrough_target_socket<PlatformTop> target_socket;

    PlatformTop(sc_core::sc_module_name m_name, sc_core::sc_object* m_storage)
        : sc_core::sc_module(m_name), m_reg_router("reg_router"), target_socket("target_socket")
    {
        auto* m_loader = dynamic_cast<gs::register_reset_loader*>(m_storage);
        require(m_loader != nullptr);
        configure_platform_storage(*m_loader);
        target_socket.bind(m_reg_router.target_socket);
        m_reg_router.initiator_socket.bind(m_loader->m_target_socket);
    }
};

GSC_MODULE_REGISTER(PlatformTop, sc_core::sc_object*);

class ResetSource : public sc_core::sc_module
{
public:
    MultiInitiatorSignalSocket<> reset;
    explicit ResetSource(sc_core::sc_module_name m_name): sc_core::sc_module(m_name), reset("reset") {}
};

GSC_MODULE_REGISTER(ResetSource);

class LoaderBench : public TestBench
{
public:
    std::string json = R"({"NAME":"block","ADDRESS":32768,"SIZE":256,
                          "MEMORY":[{"NAME":"ram","OFFSET":128,"SIZE":16}]})";
    Archive flat{ { { "block.json", { json.begin(), json.end() } }, { "block.bin", image(0x11) } } };
    Archive platform{ { { "first.reset.zip", zip_bytes({ { "first.data", image(0x22) } }) },
                        { "second.reset.zip", zip_bytes({ { "second.data", image(0x33) } }) } } };
    std::map<uint64_t, unsigned> m_filename_calls;
    Model standalone;
    Model shared;
    Model m_plain_shared;
    gs::gs_memory<> m_plain_storage;
    InitiatorTester m_plain_cpu;
    gs::register_reset_loader storage;
    gs::register_reset_loader flat_storage;
    gs::router<> cpu_router;
    InitiatorTester local_cpu;
    InitiatorTester shared_cpu;
    InitiatorTester raw_cpu;
    InitiatorTester backing_cpu;
    InitiatorTester flat_cpu;
    Container lua_platform;
    InitiatorTester lua_cpu;
    InitiatorTester lua_flat_cpu;
    InitiatorTester lua_top_cpu;
    ResetSource* m_lua_reset = nullptr;

    LoaderBench(sc_core::sc_module_name name)
        : TestBench(name)
        , standalone("standalone", flat.handle)
        , shared("shared", flat.handle)
        , m_plain_shared("plain_shared", flat.handle)
        , m_plain_storage("plain_storage")
        , m_plain_cpu("plain_cpu")
        , storage("storage")
        , flat_storage("flat_storage")
        , cpu_router("cpu_router")
        , local_cpu("local_cpu")
        , shared_cpu("shared_cpu")
        , raw_cpu("raw_cpu")
        , backing_cpu("backing_cpu")
        , flat_cpu("flat_cpu")
        , lua_platform("lua_platform")
        , lua_cpu("lua_cpu")
        , lua_flat_cpu("lua_flat_cpu")
        , lua_top_cpu("lua_top_cpu")
    {
        configure_platform_storage(storage, &m_filename_calls);
        storage.set_archive(platform.handle);
        flat_storage.set_archive(flat.handle);
        shared.reg_mem_initiator.bind(storage.m_target_socket);
        m_plain_shared.reg_mem_initiator.bind(m_plain_storage.socket);
        cpu_router.initiator_socket.bind(m_plain_shared.target_socket);
        m_plain_cpu.socket.bind(cpu_router.target_socket);
        cpu_router.initiator_socket.bind(standalone.target_socket);
        cpu_router.initiator_socket.bind(shared.target_socket);
        local_cpu.socket.bind(cpu_router.target_socket);
        shared_cpu.socket.bind(cpu_router.target_socket);
        raw_cpu.socket.bind(storage.m_target_socket);
        backing_cpu.socket.bind(storage.m_reg_memory.socket);
        flat_cpu.socket.bind(flat_storage.m_target_socket);
        auto* lua_storage = dynamic_cast<gs::register_reset_loader*>(
            sc_core::sc_find_object("Storage.lua_platform.storage"));
        auto* lua_flat = dynamic_cast<gs::register_reset_loader*>(sc_core::sc_find_object("Storage.lua_platform.flat"));
        require(lua_storage && lua_flat);
        lua_cpu.socket.bind(lua_storage->m_target_socket);
        lua_flat_cpu.socket.bind(lua_flat->m_target_socket);
        auto* m_lua_top = dynamic_cast<PlatformTop*>(sc_core::sc_find_object("Storage.lua_platform.gen_top"));
        require(m_lua_top != nullptr);
        lua_top_cpu.socket.bind(m_lua_top->target_socket);
        m_lua_reset = dynamic_cast<ResetSource*>(sc_core::sc_find_object("Storage.lua_platform.reset"));
        require(m_lua_reset != nullptr);
    }

    uint32_t read(InitiatorTester& cpu, uint64_t address)
    {
        uint32_t value = 0;
        tlm::tlm_generic_payload txn;
        txn.set_command(tlm::TLM_READ_COMMAND);
        txn.set_address(address);
        txn.set_data_ptr(reinterpret_cast<uint8_t*>(&value));
        txn.set_data_length(sizeof(value));
        txn.set_streaming_width(sizeof(value));
        auto delay = sc_core::SC_ZERO_TIME;
        cpu.socket->b_transport(txn, delay);
        EXPECT_TRUE(txn.is_response_ok());
        EXPECT_EQ(txn.get_address(), address);
        return value;
    }
};

TEST_BENCH(LoaderBench, Storage)
{
    // Reset before any access must also be safe while the storage router is lazy.
    standalone.M.reset(true);
    standalone.M.reset(false);
    storage.m_reset->write(true);
    storage.m_reset->write(false);
    EXPECT_TRUE(m_filename_calls.empty()); // No filename construction during elaboration.
    EXPECT_NE(sc_core::sc_find_object("Storage.standalone.block.ram"), nullptr);
    EXPECT_EQ(sc_core::sc_find_object("Storage.shared.block.ram"), nullptr);
    EXPECT_NE(sc_core::sc_find_object("Storage.standalone.block.reset_loader"), nullptr);
    // Deferred RAM targets must be usable, not merely present in the hierarchy.
    EXPECT_EQ(local_cpu.do_write<uint32_t>(0x480, 0x12345678u), tlm::TLM_OK_RESPONSE);
    EXPECT_EQ(read(local_cpu, 0x480), 0x12345678u);
    EXPECT_EQ(sc_core::sc_find_object("Storage.shared.block.reset_loader"), nullptr);
    // Any external storage binding selects platform operation, including plain memory.
    EXPECT_EQ(sc_core::sc_find_object("Storage.plain_shared.block.reset_loader"), nullptr);
    EXPECT_EQ(sc_core::sc_find_object("Storage.plain_shared.block.ram"), nullptr);
    EXPECT_EQ(m_plain_shared.value.get_offset(), 0x600u);
    m_plain_shared.value = 0xaabbccddu;
    EXPECT_EQ(read(m_plain_cpu, 0x600), 0xaabbccddu);
    // A platform variant's aperture may extend beyond its embedded reset image.
    EXPECT_EQ(m_plain_cpu.do_write<uint32_t>(0x740, 0x87654321u), tlm::TLM_OK_RESPONSE);
    EXPECT_EQ(read(m_plain_cpu, 0x740), 0x87654321u);
    m_plain_shared.M.reset(true);
    m_plain_shared.M.reset(false);
    EXPECT_EQ(read(m_plain_cpu, 0x600), 0xaabbccddu);
    EXPECT_NE(dynamic_cast<gs::router<>*>(sc_core::sc_find_object("Storage.shared.block.register_storage")), nullptr);
    // Every loader owns its memory. Single-entry archives need no binary name.
    EXPECT_EQ(storage.m_reg_memory.get_parent_object(), &storage);
    EXPECT_EQ(flat_storage.m_reg_memory.get_parent_object(), &flat_storage);
    EXPECT_EQ(read(flat_cpu, 0), 0x11111111u);
    // Lua creates each loader with no arguments or C++ configuration calls.
    EXPECT_EQ(read(lua_flat_cpu, 0), 0x44444444u);
    EXPECT_EQ(read(lua_cpu, 0x100), 0x55555555u);
    EXPECT_EQ(read(lua_cpu, 0x200), 0x66666666u);
    EXPECT_EQ(read(lua_top_cpu, 0x100), 0x55555555u);
    uint32_t m_changed = 0xabcdef01;
    tlm::tlm_generic_payload m_top_txn;
    m_top_txn.set_command(tlm::TLM_WRITE_COMMAND);
    m_top_txn.set_address(0x100);
    m_top_txn.set_data_ptr(reinterpret_cast<uint8_t*>(&m_changed));
    m_top_txn.set_data_length(sizeof(m_changed));
    m_top_txn.set_streaming_width(sizeof(m_changed));
    EXPECT_EQ(lua_top_cpu.socket->transport_dbg(m_top_txn), sizeof(m_changed));
    EXPECT_EQ(read(lua_cpu, 0x100), m_changed);
    tlm::tlm_dmi m_top_dmi;
    EXPECT_FALSE(lua_top_cpu.socket->get_direct_mem_ptr(m_top_txn, m_top_dmi));
    ASSERT_EQ(m_lua_reset->reset.size(), 1);
    m_lua_reset->reset[0]->write(true);
    m_lua_reset->reset[0]->write(false);
    EXPECT_EQ(read(lua_top_cpu, 0x100), 0x55555555u);
    // Direct register access initializes the private image without a CPU read.
    EXPECT_EQ(static_cast<uint32_t>(standalone.value), 0x11111111u);
    EXPECT_EQ(read(local_cpu, 0x400), 0x11111111u);
    // Releasing reset must preserve writes made while reset was asserted.
    standalone.M.reset(true);
    standalone.value = 0x12345678u;
    standalone.M.reset(false);
    EXPECT_EQ(static_cast<uint32_t>(standalone.value), 0x12345678u);
    EXPECT_EQ(read(local_cpu, 0x400), 0x12345678u);
    standalone.values[2] = 0x12345678u;
    EXPECT_EQ(read(local_cpu, 0x418), 0x12345678u);
    standalone.M.reset(true);
    standalone.M.reset(false);
    EXPECT_EQ(static_cast<uint32_t>(standalone.value), 0x11111111u);
    EXPECT_EQ(static_cast<uint32_t>(standalone.values[2]), 0x11111111u);

    // The external connection selects shared storage and configures absolute
    // register addresses using the model's platform base (0x100).
    EXPECT_EQ(standalone.value.get_offset(), 0u);
    EXPECT_EQ(shared.value.get_offset(), 0x100u);
    EXPECT_EQ(static_cast<uint32_t>(shared.value), 0x22222222u);
    EXPECT_EQ(m_filename_calls[0x100], 1u);
    shared.value = 0xabcdef01u;
    EXPECT_EQ(read(raw_cpu, 0x100), 0xabcdef01u);
    EXPECT_EQ(m_filename_calls[0x100], 1u); // Cached accesses do not call the naming function again.
    EXPECT_EQ(read(shared_cpu, 0x100), 0xabcdef01u);
    shared.values[2] = 0xabcdef02u;
    EXPECT_EQ(read(shared_cpu, 0x118), 0xabcdef02u);
    EXPECT_EQ(read(raw_cpu, 0x118), 0xabcdef02u);
    shared.M.reset(true); // A peripheral reset must not reload shared storage.
    EXPECT_EQ(read(raw_cpu, 0x100), 0xabcdef01u);

    // A first write initializes the image before applying the write.
    uint32_t written = 0x76543210u;
    tlm::tlm_generic_payload txn;
    txn.set_command(tlm::TLM_WRITE_COMMAND);
    txn.set_address(0x200);
    txn.set_data_ptr(reinterpret_cast<uint8_t*>(&written));
    txn.set_data_length(sizeof(written));
    txn.set_streaming_width(sizeof(written));
    auto delay = sc_core::SC_ZERO_TIME;
    raw_cpu.socket->b_transport(txn, delay);
    EXPECT_TRUE(txn.is_response_ok());
    EXPECT_TRUE(txn.is_dmi_allowed());
    EXPECT_EQ(read(raw_cpu, 0x200), written);
    EXPECT_EQ(read(raw_cpu, 0x204), 0x33333333u);

    storage.m_reset->write(true);
    storage.m_reset->write(false);
    EXPECT_EQ(static_cast<uint32_t>(shared.values[2]), 0x22222222u);
    EXPECT_EQ(read(raw_cpu, 0x100), 0x22222222u);
    EXPECT_EQ(read(raw_cpu, 0x200), 0x33333333u);
    tlm::tlm_dmi dmi;
    ASSERT_TRUE(raw_cpu.socket->get_direct_mem_ptr(txn, dmi));
    EXPECT_EQ(dmi.get_start_address(), 0x200u);
    EXPECT_EQ(dmi.get_end_address(), 0x203u);
    txn.set_address(0x100);
    EXPECT_FALSE(shared_cpu.socket->get_direct_mem_ptr(txn, dmi));

    // Only the module containing the starting address is initialized. An access
    // to an already loaded module must not load its neighbor, even when it spans both.
    std::array<uint8_t, 0x200> sentinel;
    sentinel.fill(0x77);
    txn.set_command(tlm::TLM_WRITE_COMMAND);
    txn.set_address(0x100);
    txn.set_data_ptr(sentinel.data());
    txn.set_data_length(sentinel.size());
    txn.set_streaming_width(sentinel.size());
    ASSERT_EQ(backing_cpu.socket->transport_dbg(txn), sentinel.size());
    storage.m_reset->write(true);
    storage.m_reset->write(false);
    EXPECT_EQ(read(raw_cpu, 0x100), 0x22222222u);
    uint32_t untouched = 0;
    txn.set_command(tlm::TLM_READ_COMMAND);
    txn.set_address(0x200);
    txn.set_data_ptr(reinterpret_cast<uint8_t*>(&untouched));
    txn.set_data_length(sizeof(untouched));
    txn.set_streaming_width(sizeof(untouched));
    EXPECT_EQ(backing_cpu.socket->transport_dbg(txn), sizeof(untouched));
    EXPECT_EQ(untouched, 0x77777777u);

    std::array<uint8_t, 8> boundary{};
    txn.set_address(0x1fc);
    txn.set_data_ptr(boundary.data());
    txn.set_data_length(boundary.size());
    txn.set_streaming_width(boundary.size());
    EXPECT_EQ(raw_cpu.socket->transport_dbg(txn), boundary.size());
    for (size_t i = 0; i < boundary.size(); ++i) EXPECT_EQ(boundary[i], i < 4 ? 0x22 : 0x77);
    EXPECT_FALSE(raw_cpu.socket->get_direct_mem_ptr(txn, dmi));
    EXPECT_EQ(read(raw_cpu, 0x200), 0x33333333u);

    // Router callbacks still use the same initialized storage; direct register
    // accesses from a callback do not recursively invoke that callback.
    storage.m_reset->write(true);
    storage.m_reset->write(false);
    unsigned callbacks = 0;
    shared.value.pre_read([&](tlm::tlm_generic_payload&, sc_core::sc_time&) {
        ++callbacks;
        shared.value = static_cast<uint32_t>(shared.value) + 1;
    });
    EXPECT_EQ(read(shared_cpu, 0x100), 0x22222223u);
    EXPECT_EQ(callbacks, 1u);

    txn.set_address(0xfff);
    EXPECT_EQ(raw_cpu.socket->transport_dbg(txn), 0u);
    EXPECT_EQ(txn.get_response_status(), tlm::TLM_ADDRESS_ERROR_RESPONSE);
    EXPECT_EQ(txn.get_address(), 0xfffu);
}

} // namespace

int sc_main(int argc, char* argv[])
{
    ArchiveFile lua_flat({ { "reset.data", image(0x44) } });
    ArchiveFile lua_platform({ { "first.reset.zip", zip_bytes({ { "first.data", image(0x55) } }) },
                               { "second.reset.zip", zip_bytes({ { "second.data", image(0x66) } }) } });
    require(setenv("REGISTER_RESET_TEST_FLAT", lua_flat.path.c_str(), 1) == 0);
    require(setenv("REGISTER_RESET_TEST_PLATFORM", lua_platform.path.c_str(), 1) == 0);
    // Exercise register DMI probes through the unchanged storage router with
    // payload tracing enabled, including reacquisition after reset.
    scp::LoggingGuard logging(scp::LogConfig().logAsync(false).logLevel(scp::log::DBGTRACE));
    gs::ConfigurableBroker broker({
        { "Storage.standalone.target_socket.address", cci::cci_value(0x400) },
        { "Storage.standalone.target_socket.size", cci::cci_value(0x100) },
        { "Storage.standalone.target_socket.relative_addresses", cci::cci_value(true) },
        { "Storage.shared.target_socket.address", cci::cci_value(0x100) },
        { "Storage.shared.target_socket.size", cci::cci_value(0x100) },
        { "Storage.shared.target_socket.relative_addresses", cci::cci_value(false) },
        { "Storage.plain_shared.target_socket.address", cci::cci_value(0x600) },
        { "Storage.plain_shared.target_socket.size", cci::cci_value(0x180) },
        { "Storage.plain_shared.target_socket.relative_addresses", cci::cci_value(false) },
        { "Storage.plain_storage.target_socket.address", cci::cci_value(0) },
        { "Storage.plain_storage.target_socket.size", cci::cci_value(0x1000) },
        { "Storage.storage.target_socket.size", cci::cci_value(0x1000) },
        { "Storage.storage.zipfile", cci::cci_value("platform.zip") },
        { "Storage.flat_storage.target_socket.size", cci::cci_value(0x1000) },
        { "Storage.flat_storage.zipfile", cci::cci_value("flat.zip") },
        { "Storage.flat_storage.binary", cci::cci_value("block.bin") },
    });
    cci::cci_originator originator("sc_main");
    auto broker_handle = broker.create_broker_handle(originator);
    ArgParser args{ broker_handle, argc, argv };
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
