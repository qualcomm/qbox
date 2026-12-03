/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#ifndef GS_REGISTER_RESET_LOADER_H
#define GS_REGISTER_RESET_LOADER_H

#include <gs_memory.h>
#include <module_factory_registery.h>
#include <tlm_utils/simple_initiator_socket.h>
#include <algorithm>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace gs {

// Lazy reset-image storage for TLM initiators, with an internal backing memory.
class register_reset_loader : public sc_core::sc_module
{
    SCP_LOGGER();

public:
    // Module base address -> { module size in bytes, module name }.
    using module_map = std::map<uint64_t, std::pair<uint64_t, std::string>>;
    // Archive entry and optional nested binary entry (empty for a flat entry).
    using image_names = std::pair<std::string, std::string>;
    using image_name_callback = std::function<image_names(uint64_t, const std::string&)>;

    tlm_utils::multi_passthrough_target_socket<register_reset_loader, DEFAULT_TLM_BUSWIDTH> m_target_socket;

private:
    tlm_utils::simple_initiator_socket<register_reset_loader, DEFAULT_TLM_BUSWIDTH> m_initiator_socket;

public:
    TargetSignalSocket<bool> m_reset;
    cci::cci_param<std::string> m_zipfile;
    cci::cci_param<std::string> m_binary;

    gs_memory<> m_reg_memory;

    explicit register_reset_loader(sc_core::sc_module_name m_name)
        : sc_core::sc_module(m_name)
        , m_target_socket("target_socket")
        , m_initiator_socket("initiator_socket")
        , m_reset("reset")
        , m_zipfile("zipfile", "", "Register reset archive")
        , m_binary("binary", "", "Reset image entry; empty selects the archive's only entry")
        , m_reg_memory("reg_memory", memory_size())
    {
        m_initiator_socket.bind(m_reg_memory.socket);
        m_target_socket.register_b_transport(this, &register_reset_loader::b_transport);
        m_target_socket.register_transport_dbg(this, &register_reset_loader::transport_dbg);
        m_target_socket.register_get_direct_mem_ptr(this, &register_reset_loader::get_direct_mem_ptr);
        m_initiator_socket.register_invalidate_direct_mem_ptr(this, &register_reset_loader::invalidate);
        // Drop pointers and reload images on the next access after reset.
        m_reset.register_value_changed_cb([this](bool m_asserted) {
            if (!m_asserted) return;
            m_loaded.clear();
            if (sc_core::sc_get_status() >= sc_core::SC_END_OF_ELABORATION)
                invalidate(0, std::numeric_limits<uint64_t>::max());
        });
    }

    // Generated models own their embedded archive for the loader's lifetime.
    void set_archive(zip_t* m_embedded_archive)
    {
        if (sc_core::sc_get_status() >= sc_core::SC_END_OF_ELABORATION || m_archive || !m_embedded_archive)
            SCP_FATAL(()) << "Set the embedded reset archive once before elaboration ends";
        m_archive = m_embedded_archive;
    }

    // Copies an lvalue map or takes ownership of an rvalue map. No ZIP work or
    // filename construction is performed until a module is first accessed.
    void set_module_map(module_map m_modules, image_name_callback m_names)
    {
        if (sc_core::sc_get_status() >= sc_core::SC_END_OF_ELABORATION)
            SCP_FATAL(()) << "Set the module map before elaboration ends";
        if (!m_modules.empty() && !m_names) SCP_FATAL(()) << "A module map requires an image naming callback";
        m_mod_addr_name_map = std::move(m_modules);
        m_image_names = std::move(m_names);
    }

private:
    module_map m_mod_addr_name_map;
    image_name_callback m_image_names;
    std::set<uint64_t> m_loaded;
    std::set<int> m_dmi_initiators;
    // Borrowed from a generated model, or null for file-based loading.
    zip_t* m_archive = nullptr;

    uint64_t memory_size()
    {
        auto m_broker = cci::cci_get_broker();
        const std::string m_target = std::string(name()) + ".target_socket";
        const auto m_size = gs::cci_get<uint64_t>(m_broker, m_target + ".size");
        if (!m_size) SCP_FATAL(()) << "Register storage requires a nonzero target_socket.size";
        if (!m_broker.has_preset_value(m_target + ".address"))
            m_broker.set_preset_cci_value(m_target + ".address", cci::cci_value(0));
        if (!m_broker.has_preset_value(m_target + ".relative_addresses"))
            m_broker.set_preset_cci_value(m_target + ".relative_addresses", cci::cci_value(false));
        // Register storage uses offsets from zero, including platform physical
        // addresses. Do not subtract a module base a second time here.
        m_broker.set_preset_cci_value(std::string(name()) + ".reg_memory.target_socket.address", cci::cci_value(0));
        return m_size;
    }

    module_map::const_iterator find_module(uint64_t m_address) const
    {
        auto m_it = m_mod_addr_name_map.upper_bound(m_address);
        if (m_it == m_mod_addr_name_map.begin()) return m_mod_addr_name_map.end();
        --m_it;
        return m_address - m_it->first < m_it->second.first ? m_it : m_mod_addr_name_map.end();
    }

    void load_reset_image_if_needed(uint64_t m_address, const char* m_transport = nullptr,
                                    const char* m_command = nullptr)
    {
        if (m_mod_addr_name_map.empty()) {
            if (m_loaded.count(0)) return;
            m_reg_memory.load.zip_file_load(m_archive, m_zipfile, 0, m_binary, 0, m_reg_memory.size());
            m_loaded.insert(0);
            return;
        }
        const auto m_it = find_module(m_address);
        if (m_it == m_mod_addr_name_map.end()) return;
        // Reuse the module lookup to log every transport, not just the first load.
        if (m_transport && !m_it->second.second.empty())
            SCP_DEBUG(()) << m_transport << ": " << m_command << " to Register at address: 0x" << std::hex << m_address
                          << " which belongs to Module: [" << m_it->second.second << "]";
        if (m_loaded.count(m_it->first)) return;
        const auto m_files = m_image_names(m_it->first, m_it->second.second);
        m_reg_memory.load.zip_file_load(m_archive, m_zipfile, m_it->first, m_files.first, 0, m_it->second.first,
                                        !m_files.second.empty(), m_files.second);
        m_loaded.insert(m_it->first);
    }

    void b_transport(int, tlm::tlm_generic_payload& m_txn, sc_core::sc_time& m_delay)
    {
        load_reset_image_if_needed(m_txn.get_address(), "b_transport", txn_command_str(m_txn));
        m_initiator_socket->b_transport(m_txn, m_delay);
    }

    unsigned transport_dbg(int, tlm::tlm_generic_payload& m_txn)
    {
        load_reset_image_if_needed(m_txn.get_address(), "transport_dbg", txn_command_str(m_txn));
        return m_initiator_socket->transport_dbg(m_txn);
    }

    static const char* txn_command_str(const tlm::tlm_generic_payload& m_txn)
    {
        switch (m_txn.get_command()) {
        case tlm::TLM_READ_COMMAND:
            return "READ";
        case tlm::TLM_WRITE_COMMAND:
            return "WRITE";
        case tlm::TLM_IGNORE_COMMAND:
            return "IGNORE";
        default:
            return "UNKNOWN";
        }
    }

    bool get_direct_mem_ptr(int m_id, tlm::tlm_generic_payload& m_txn, tlm::tlm_dmi& m_dmi)
    {
        // Legacy register-array operator[] needs a pointer to the whole bank.
        // Never expose neighboring unloaded images through that pointer.
        const uint64_t m_address = m_txn.get_address();
        const auto m_length = std::max(1u, m_txn.get_data_length());
        load_reset_image_if_needed(m_address);
        if (!m_mod_addr_name_map.empty()) {
            const auto m_it = find_module(m_address);
            if (m_it == m_mod_addr_name_map.end() || m_length > m_it->second.first - (m_address - m_it->first))
                return false;
            const auto m_next = std::next(m_it);
            if (m_next != m_mod_addr_name_map.end() && m_length > m_next->first - m_address) return false;
        }
        if (!m_initiator_socket->get_direct_mem_ptr(m_txn, m_dmi)) return false;
        if (m_length - 1 > std::numeric_limits<uint64_t>::max() - m_address) return false;
        const auto m_last = m_address + m_length - 1;
        if (m_dmi.get_start_address() > m_address || m_dmi.get_end_address() < m_last) return false;
        m_dmi.set_dmi_ptr(m_dmi.get_dmi_ptr() + (m_address - m_dmi.get_start_address()));
        m_dmi.set_start_address(m_address);
        m_dmi.set_end_address(m_last);
        m_dmi_initiators.insert(m_id);
        return true;
    }

    void invalidate(sc_dt::uint64 m_start, sc_dt::uint64 m_end)
    {
        // Only initiators that received a pointer need an invalidation.
        // In particular, a reset before the first access has nothing to revoke.
        for (int m_i : m_dmi_initiators) m_target_socket[m_i]->invalidate_direct_mem_ptr(m_start, m_end);
    }
};

} // namespace gs

using register_reset_loader = gs::register_reset_loader;
GSC_MODULE_REGISTER(register_reset_loader);

#endif
