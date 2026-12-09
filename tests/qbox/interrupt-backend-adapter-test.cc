/* Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: BSD-3-Clause-Clear */

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

#include <gtest/gtest.h>
#include <cciutils.h>
#include <aplic-sifive.h>
#include <riscv-aclint-mtimer.h>

namespace {

struct UnrelatedModule : sc_core::sc_module {
    explicit UnrelatedModule(sc_core::sc_module_name name): sc_module(name) {}
};

// A new process gives each test a fresh SystemC kernel and QEMU state.
void isolated(const std::function<void()>& body)
{
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (!child) {
        try {
            body();
        } catch (const std::exception& error) {
            ADD_FAILURE() << "Unexpected exception: " << error.what();
        }
        std::cout << std::flush;
        std::cerr << std::flush;
        _exit(::testing::Test::HasFailure() ? 1 : 0);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "child status=" << status;
}

template <typename Function>
struct NoOp;

template <typename Return, typename... Args>
struct NoOp<Return (*)(Args...)> {
    static Return call(Args...)
    {
        if constexpr (!std::is_void_v<Return>) return {};
    }
};

LibQemuExports* fake_init(int, char**)
{
    static LibQemuExports exports{};
    // LibQemu::init installs these callbacks even for a loader-only test.
    exports.set_cpu_end_of_loop_cb = &NoOp<decltype(exports.set_cpu_end_of_loop_cb)>::call;
    exports.set_cpu_kick_cb = &NoOp<decltype(exports.set_cpu_kick_cb)>::call;
    exports.set_iommu_translate_cb = &NoOp<decltype(exports.set_iommu_translate_cb)>::call;
    exports.set_iommu_attrs_to_index_cb = &NoOp<decltype(exports.set_iommu_attrs_to_index_cb)>::call;
    exports.set_iommu_num_indexes_cb = &NoOp<decltype(exports.set_iommu_num_indexes_cb)>::call;
    return &exports;
}

void marker_a() {}
void marker_b() {}

class FakeLibrary : public qemu::LibraryIface
{
public:
    void* marker;
    std::vector<std::string> lookups;
    explicit FakeLibrary(void* value): marker(value) {}
    bool symbol_exists(const char* name) override { return get_symbol(name) != nullptr; }
    void* get_symbol(const char* name) override
    {
        lookups.emplace_back(name);
        if (!std::strcmp(name, LIBQEMU_INIT_SYM_STR)) return reinterpret_cast<void*>(fake_init);
        if (!std::strcmp(name, "instance-probe")) return marker;
        return nullptr;
    }
};

class FakeLoader : public qemu::LibraryLoaderIface
{
public:
    std::shared_ptr<FakeLibrary> library;
    unsigned loads = 0;
    explicit FakeLoader(void* marker): library(std::make_shared<FakeLibrary>(marker)) {}
    LibraryIfacePtr load_library(const std::string&, bool) override
    {
        ++loads;
        return library;
    }
    const char* get_lib_ext() override { return "so"; }
    const char* get_last_error() override { return "fake loader"; }
};

// Keep the real init/export table; hide only one optional helper. This checks
// that the production wrapper rejects absence through LibraryIface itself.
class HiddenHelperLibrary : public qemu::LibraryIface
{
    qemu::LibraryLoaderIface::LibraryIfacePtr m_real;
public:
    explicit HiddenHelperLibrary(qemu::LibraryLoaderIface::LibraryIfacePtr real): m_real(std::move(real)) {}
    bool symbol_exists(const char* name) override { return get_symbol(name) != nullptr; }
    void* get_symbol(const char* name) override
    {
        if (!std::strcmp(name, "riscv_aplic_add_child")) return nullptr;
        return m_real->get_symbol(name);
    }
};

class HiddenHelperLoader : public qemu::LibraryLoaderIface
{
public:
    LibraryIfacePtr load_library(const std::string& name, bool separate) override
    {
        return std::make_shared<HiddenHelperLibrary>(
            qemu::get_default_lib_loader().load_library(name, separate));
    }
    const char* get_lib_ext() override { return qemu::get_default_lib_loader().get_lib_ext(); }
    const char* get_last_error() override { return qemu::get_default_lib_loader().get_last_error(); }
};

void aplic_parameters(const std::string& name, unsigned sources = 4)
{
    auto broker = cci::cci_get_global_broker(cci::cci_originator("adapter-tests"));
    broker.set_preset_cci_value(name + ".num_irqs", cci::cci_value(sources));
    broker.set_preset_cci_value(name + ".num_harts", cci::cci_value(1u));
    broker.set_preset_cci_value(name + ".aperture_size", cci::cci_value(0x8000ULL));
}

void reset_completed(void* opaque)
{
    ++*static_cast<std::atomic<unsigned>*>(opaque);
}

} // namespace

TEST(InterruptBackendAdapter, LookupRequiresInitializationAndFailsOnMissingHelper)
{
    isolated([] {
        FakeLoader loader(reinterpret_cast<void*>(marker_a));
        qemu::LibQemu instance(loader, "fake.so");
        EXPECT_THROW(instance.get_backend_symbol("instance-probe"), std::logic_error);
        EXPECT_EQ(loader.loads, 0u);
        instance.push_qemu_arg("loader-test");
        instance.init();
        EXPECT_THROW(instance.get_backend_symbol("riscv_aplic_add_child"), std::runtime_error);
        EXPECT_EQ(loader.loads, 1u); // No alternate load or fallback lookup.
        EXPECT_EQ(loader.library->lookups.back(), "riscv_aplic_add_child");
    });
}

TEST(InterruptBackendAdapter, LookupUsesOnlyTheOwningLibrary)
{
    isolated([] {
        FakeLoader first(reinterpret_cast<void*>(marker_a));
        FakeLoader second(reinterpret_cast<void*>(marker_b));
        qemu::LibQemu a(first, "same-name.so"), b(second, "same-name.so");
        a.push_qemu_arg("first"); b.push_qemu_arg("second");
        a.init(); b.init();
        const auto a_symbol = a.get_backend_symbol("instance-probe");
        const auto a_lookups = first.library->lookups.size();
        const auto b_symbol = b.get_backend_symbol("instance-probe");
        EXPECT_EQ(first.library->lookups.size(), a_lookups);
        EXPECT_NE(a_symbol, b_symbol);
        EXPECT_EQ(a.get_backend_symbol("instance-probe"), a_symbol);
        EXPECT_EQ(first.loads, 1u); EXPECT_EQ(second.loads, 1u);
    });
}

TEST(InterruptBackendAdapter, RejectsWrongInstanceAndParentTypes)
{
    isolated([] {
        UnrelatedModule unrelated("unrelated");
        EXPECT_THROW(aplic_sifive("bad_instance", &unrelated), std::invalid_argument);
        QemuInstanceManager manager("manager");
        QemuInstance a("a", &manager, "RISCV64"), b("b", &manager, "RISCV64");
        aplic_sifive root("root", a);
        EXPECT_THROW(aplic_sifive_child("bad_parent", &a, &unrelated), std::invalid_argument);
        EXPECT_THROW(aplic_sifive_child("foreign_child", &b, &root), std::invalid_argument);
        EXPECT_FALSE(a.is_inited()); EXPECT_FALSE(b.is_inited());
    });
}

TEST(InterruptBackendAdapter, RejectsUnsupportedDeviceAndDeliveryMode)
{
    isolated([] {
        QemuInstanceManager manager("manager");
        QemuInstance instance("instance", &manager, "RISCV64");
        aplic_sifive wrong_type("wrong_type", instance);
        wrong_type.set_qom_type("rv64-riscv-cpu");
        EXPECT_THROW(wrong_type.before_end_of_elaboration(), std::invalid_argument);
        aplic_sifive msi("msi", instance);
        msi.p_msimode = true;
        EXPECT_THROW(msi.before_end_of_elaboration(), std::invalid_argument);
        EXPECT_FALSE(instance.is_inited());
    });
}

TEST(InterruptBackendAdapter, RejectsWrongDomainModesAndSourceCounts)
{
    isolated([] {
        aplic_parameters("root", 4);
        aplic_parameters("child", 4);
        QemuInstanceManager manager("manager");
        QemuInstance instance("instance", &manager, "RISCV64");
        aplic_sifive root("root", instance);
        aplic_sifive_child child("child", &instance, &root);
        child.p_mmode = true;
        EXPECT_THROW(child.before_end_of_elaboration(), std::invalid_argument);
        child.p_mmode = false; root.p_mmode = false;
        EXPECT_THROW(child.before_end_of_elaboration(), std::invalid_argument);
        root.p_mmode = true; child.p_num_irqs = 3;
        EXPECT_THROW(child.before_end_of_elaboration(), std::invalid_argument);
        EXPECT_FALSE(instance.is_inited());
    });
}

TEST(InterruptBackendAdapter, LinksOnceAndRejectsASecondChild)
{
    isolated([] {
        for (const char* name : {"root", "first", "second"}) aplic_parameters(name);
        QemuInstanceManager manager("manager");
        QemuInstance instance("instance", &manager, "RISCV64");
        aplic_sifive root("root", instance);
        aplic_sifive_child first("first", &instance, &root), second("second", &instance, &root);
        // Deliberately visit the child before the parent.
        EXPECT_NO_THROW(first.before_end_of_elaboration());
        EXPECT_NO_THROW(first.before_end_of_elaboration());
        EXPECT_THROW(second.before_end_of_elaboration(), std::invalid_argument);
        EXPECT_EQ(root.irq_in.size(), 5u); EXPECT_EQ(first.irq_in.size(), 0u);
    });
}

TEST(InterruptBackendAdapter, MissingHelperStopsAPLICLinkBeforeRealization)
{
    isolated([] {
        aplic_parameters("root"); aplic_parameters("child");
        HiddenHelperLoader loader;
        QemuInstance instance("instance", loader, qemu::Target::RISCV64);
        aplic_sifive root("root", instance);
        aplic_sifive_child child("child", &instance, &root);
        EXPECT_THROW(child.before_end_of_elaboration(), std::runtime_error);
    });
}

TEST(InterruptBackendAdapter, RealBackendLookupIsStableAndIsolatedAcrossInstances)
{
    isolated([] {
        QemuInstanceManager manager("manager");
        QemuInstance a("a", &manager, "RISCV64"), b("b", &manager, "RISCV64");
        auto* a_symbol = a.get().get_backend_symbol("riscv_aplic_add_child");
        auto* b_symbol = b.get().get_backend_symbol("riscv_aplic_add_child");
        EXPECT_NE(a_symbol, b_symbol);
        EXPECT_EQ(a.get().get_backend_symbol("riscv_aplic_add_child"), a_symbol);
        EXPECT_EQ(b.get().get_backend_symbol("riscv_aplic_add_child"), b_symbol);
    });
}

TEST(InterruptBackendAdapter, DestroyedTimerWrapperLeavesNoResetCallback)
{
    isolated([] {
        auto broker = cci::cci_get_global_broker(cci::cci_originator("adapter-tests"));
        broker.set_preset_cci_value("timer.num_harts", cci::cci_value(1u));
        broker.set_preset_cci_value("timer.time_base", cci::cci_value(0x7ff8ULL));
        broker.set_preset_cci_value("timer.aperture_size", cci::cci_value(0x8000ULL));
        broker.set_preset_cci_value("timer.reset_timecmp_configured", cci::cci_value(true));
        QemuInstanceManager manager("manager");
        QemuInstance instance("instance", &manager, "RISCV64");
        auto cpu = instance.get().object_new("rv64-riscv-cpu", "cpu");
        cpu.set_prop_uint("hartid", 0);
        cpu.set_prop_bool("realized", true);
        qemu::CpuRiscv64(cpu).set_soft_stopped(true);
        auto timer = std::make_unique<riscv_aclint_mtimer>("timer", instance);
        timer->before_end_of_elaboration(); timer->end_of_elaboration();
        // Retain the native device/MMIO after destroying its SystemC wrapper.
        auto device = timer->get_qemu_dev();
        auto region = qemu::SysBusDevice(device).mmio_get_region(0);
        using ResetFunction = void (*)(void (*)(void*), void*);
        auto register_reset = reinterpret_cast<ResetFunction>(instance.get().get_backend_symbol("qemu_register_reset"));
        auto unregister_reset = reinterpret_cast<ResetFunction>(instance.get().get_backend_symbol("qemu_unregister_reset"));
        std::atomic<unsigned> completed{0};
        register_reset(reset_completed, &completed);
        instance.get().finish_qemu_init();
        qemu::MemoryRegion::MemTxAttrs attrs{};
        uint64_t value = 0;
        {
            qemu::IothreadLockGuard lock(instance);
            EXPECT_EQ(region.dispatch_read(0, &value, 8, attrs), qemu::MemoryRegionOps::MemTxOK);
        }
        EXPECT_EQ(value, UINT64_MAX); // The live wrapper participated in reset.
        timer.reset();
        constexpr uint64_t sentinel = 0x123456789abcdef0ULL;
        {
            qemu::IothreadLockGuard lock(instance);
            EXPECT_EQ(region.dispatch_write(0, sentinel, 8, attrs), qemu::MemoryRegionOps::MemTxOK);
        }
        const auto before = completed.load();
        {
            qemu::IothreadLockGuard lock(instance);
            instance.get().system_reset();
        }
        for (unsigned wait = 0; completed.load() == before && wait < 500; ++wait)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        EXPECT_EQ(completed.load(), before + 1);
        {
            qemu::IothreadLockGuard lock(instance);
            EXPECT_EQ(region.dispatch_read(0, &value, 8, attrs), qemu::MemoryRegionOps::MemTxOK);
        }
        EXPECT_EQ(value, sentinel); // A stale wrapper callback would overwrite it.
        {
            qemu::IothreadLockGuard lock(instance);
            unregister_reset(reset_completed, &completed);
        }
    });
}

int sc_main(int argc, char* argv[])
{
    gs::ConfigurableBroker broker({{"log_level", cci::cci_value(4)}});
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
