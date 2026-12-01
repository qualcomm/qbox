/* SPDX-License-Identifier: BSD-3-Clause */
#include <systemc>
#include <cci/utils/broker.h>
#include <cciutils.h>
#include <gs_memory.h>
#include <cortex-r52.h>
#include <reset_gpio.h>
#include <ports/initiator-signal-socket.h>
#include <tlm_utils/tlm_quantumkeeper.h>
#include <iostream>
#include <string>
#include <array>
#include <chrono>
#include <thread>

class R52Counter : public gs::gs_memory<>
{
public:
    std::array<uint64_t, 6> writes{};
    R52Counter(sc_core::sc_module_name name): gs::gs_memory<>(name, 4096) {}

    void b_transport(int id, tlm::tlm_generic_payload& txn, sc_core::sc_time& delay) override
    {
        gs::gs_memory<>::b_transport(id, txn, delay);
        if (txn.is_write() && txn.get_address() == 0x100 && !txn.is_response_error()) ++writes.at(id);
    }

    bool get_direct_mem_ptr(int id, tlm::tlm_generic_payload& txn, tlm::tlm_dmi& dmi) override
    {
        if (txn.get_address() >= 0x100) return false;
        if (!gs::gs_memory<>::get_direct_mem_ptr(id, txn, dmi)) return false;
        dmi.set_end_address(0xff); // Code only; counter writes must reach SystemC.
        return true;
    }
};

// One real QEMU instance; no firmware, drivers or stub reset callbacks.
class ResetRuntimeTest : public sc_core::sc_module
{
    QemuInstanceManager manager;
    QemuInstance instance;
    R52Counter memory;
    sc_core::sc_vector<cpu_arm_cortexR52> cpus;
    reset_gpio bridge;
    sc_core::sc_port<sc_core::sc_signal_inout_if<bool>, 0, sc_core::SC_ZERO_OR_MORE_BOUND> source;
    InitiatorSignalSocket<bool> power;
    gs::async_event keep_alive; // Keep SystemC alive while all QKs are stopped for reset.
    std::string mode;

    void check_running()
    {
        const auto before = memory.writes;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;) {
            instance.get().lock_iothread();
            bool valid = true;
            for (size_t i = 0; i < cpus.size(); ++i) {
                const bool running = i == 0 || mode == "stress";
                valid &= cpus[i].can_run() == running;
                if (running) valid &= memory.writes[i] >= before[i] + 2;
            }
            instance.get().unlock_iothread();
            if (valid) break;
            if (std::chrono::steady_clock::now() >= deadline) {
                std::cerr << "RUNNING_TIMEOUT " << completed << std::endl;
                sc_assert(false);
            }
            wait(100, sc_core::SC_US);
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); // Test-only host scheduling yield.
        }
        std::cout << "GUEST_PROGRESS " << completed << ":";
        for (size_t i = 0; i < cpus.size(); ++i) std::cout << " " << memory.writes[i] - before[i];
        std::cout << std::endl;
    }

    void run()
    {
        check_running();
        for (int i = 0; i < 3; ++i) {
            for (int port = 0; port < source.size(); ++port) source[port]->write(true);
            // Diagnostic only: external in-flight power requests have no reset ordering contract.
            if (mode == "power-pending") power->write(true);
            wait(sc_core::SC_ZERO_TIME);
            for (int port = 0; port < source.size(); ++port) source[port]->write(false);
            ++completed;
            std::cout << "BRIDGE_RETURN " << completed << std::endl;
            check_running();
        }
        keep_alive.async_detach_suspending();
        sc_core::sc_stop();
    }

public:
    int completed = 0;
    SC_HAS_PROCESS(ResetRuntimeTest);
    ResetRuntimeTest(sc_core::sc_module_name name, const std::string& test_mode)
        : sc_core::sc_module(name)
        , manager("manager")
        , instance("qemu", &manager, qemu::Target::AARCH64)
        , memory("memory")
        , cpus("cpu", 6, [this](const char* n, size_t) { return new cpu_arm_cortexR52(n, instance); })
        , bridge("bridge", instance)
        , source("source")
        , power("power")
        , mode(test_mode)
    {
        uint32_t loop[] = { 0xe3a00c01, 0xe3a01001, 0xe5801000, 0xeafffffd }; // mov r0,#256; mov r1,#1; str; b str
        memory.load.ptr_load(reinterpret_cast<uint8_t*>(loop), 0, sizeof(loop));
        for (size_t i = 0; i < cpus.size(); ++i) {
            auto& cpu = cpus[i];
            cpu.p_mp_affinity = i;
            cpu.p_cntfrq_hz = 19200000;
            cpu.p_start_powered_off = i != 0 && mode != "stress";
            if (mode != "individual") cpu.p_reset_is_system = true;
            cpu.socket.bind(memory.socket);
            if (mode != "individual" || i == 0) source.bind(cpu.reset);
        }
        if (mode != "individual") source.bind(bridge.reset_in);
        power.bind(cpus[1].power_on);
        SC_THREAD(run);
    }
};

int sc_main(int argc, char* argv[])
{
    const std::string mode = argc > 1 ? argv[1] : "system";
    if (mode != "system" && mode != "stress" && mode != "individual" && mode != "power-pending") return 2;
    scp::LoggingGuard logging(scp::LogConfig().logAsync(false).logLevel(scp::log::INFO));
    gs::ConfigurableBroker broker;
    auto handle = broker.create_broker_handle(cci::cci_originator("sc_main"));
#ifdef RESET_RUNTIME_LIBDIR
    handle.set_preset_cci_value("Qbox.libdir", cci::cci_value(RESET_RUNTIME_LIBDIR));
#endif
    handle.set_preset_cci_value("test.qemu.tcg_mode", cci::cci_value("MULTI"));
    handle.set_preset_cci_value("test.qemu.sync_policy", cci::cci_value("multithread-unconstrained"));
    tlm_utils::tlm_quantumkeeper::set_global_quantum(sc_core::sc_time(10, sc_core::SC_MS));
    ResetRuntimeTest test("test", mode);
    sc_core::sc_start();
    return test.completed == 3 ? 0 : 1;
}
