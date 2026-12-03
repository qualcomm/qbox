/*
 * Copyright (c) 2024 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _REG_MODEL_MAKER_H
#define _REG_MODEL_MAKER_H

#include <systemc>
#include <cci_configuration>
#include <scp/report.h>
#include <rapidjson/include/rapidjson/document.h>
#include <cciutils.h>
#include <zip_loader.h>
#include <gs_memory.h>
#include <router.h>
#include <reg_router.h>
#include <register_reset_loader.h>
#include <registers.h>
#include <tlm_sockets_buswidth.h>
#include <ports/initiator-signal-socket.h>
#include <cstdlib>
#include <set>
#include <string>
#include <memory>
#include <vector>
#include <limits>
#include <map>
#include <list>
#include <algorithm>
#include <utility>

namespace gs {

class json_zip_archive
{
    SCP_LOGGER((), "json_zip_archive");

    std::set<std::string> m_loaded;
    std::vector<uint8_t> m_bin_file_data;
    zip_t* m_archive;
    bool m_base_address_captured;
    uint64_t m_base_address;
    uint64_t m_parent_model_base_addr;
    uint64_t m_max_size;
    std::string m_archive_name;

public:
    json_zip_archive(zip_t* archive);

    zip_t* get_zip_archive_ptr();

    std::string get_archive_name();

    uint64_t getNumber(rapidjson::Value& v)
    {
        if (v.IsNumber()) {
            return v.GetUint64();
        }
        if (v.IsString()) {
            const char* p = v.GetString();
            return std::strtoull(p, nullptr, 0);
        }
        SCP_FATAL(())("JSON Number neither number, nor string!");
        return 0;
    }

    std::vector<std::string> get_file_names_in_zip_archive();

    std::string get_json_topname();

    std::string get_bin_file_name();

    uint64_t get_bin_file_size();

    rapidjson::Document& get_json(std::string file, rapidjson::Document& d);

private:
    template <class T>
    void cci_set(cci::cci_broker_handle broker, std::string n, T value)
    {
        if (!broker.has_preset_value(n)) {
            SCP_DEBUG(())("set {} to {}", n, value);
            broker.set_preset_cci_value(n, cci::cci_value(value));
        } else {
            SCP_FATAL(())("Trying to re-set a value? {}", n);
        }
    }

public:
    bool json_read_cci(cci::cci_broker_handle broker, std::string sc_name, std::string _path = "",
                       rapidjson::Value* _node = nullptr, bool top = true)
    {
        std::string module_path = _path.empty() ? get_json_topname() : _path;

        rapidjson::Document json_doc;
        rapidjson::Value& node = _node ? *_node : get_json(module_path + ".json", json_doc);

        if (node.IsNull()) return false;

        sc_name.erase(remove_if(sc_name.begin(), sc_name.end(), isspace), sc_name.end());
        if (m_loaded.count(sc_name)) return true;
        m_loaded.insert(sc_name);

        SCP_INFO(())
        ("JSON read into sc object {} from JSON node {}", sc_name, node["NAME"].GetString());

        if (node.HasMember("ADDRESS") && !m_base_address_captured) {
            uint64_t bin_file_size = get_bin_file_size();
            uint64_t size = 0;
            if (node.HasMember("SIZE")) size = getNumber(node["SIZE"]);
            m_max_size = std::max(size, bin_file_size);
            SCP_TRACE(())("Setting {}.reg_memory", sc_name);
            m_base_address = getNumber(node["ADDRESS"]);
            m_parent_model_base_addr = m_base_address;
            std::string parent_mod_name = sc_name.substr(0, sc_name.find_last_of('.'));
            if (broker.has_preset_value(parent_mod_name + ".target_socket.address")) {
                broker.get_preset_cci_value(parent_mod_name + ".target_socket.address")
                    .template try_get<uint64_t>(m_parent_model_base_addr);
            } else {
                SCP_WARN(())
                ("{} is not connected to a router, or not configured properly", parent_mod_name);
            }
            m_base_address_captured = true;
        }
        if (node.HasMember("MODULES")) {
            auto mods = node["MODULES"].GetArray();
            for (auto& mod : mods) {
                if (mod.IsObject()) {
                    if (!mod.HasMember("INST_HIER")) {
                        SCP_FATAL(())
                        ("Missing INST_HIER entry while parsing JSON config file in archive: {}", get_archive_name());
                    }
                    std::string mod_name = mod["NAME"].GetString();
                    std::string sn = sc_name + "." + mod_name;
                    json_read_cci(broker, sn, module_path, &mod, false);
                    if (mod.HasMember("OFFSET")) {
                        cci_set(broker, sn + ".target_socket.chained", false);
                    }
                }
            }
        }
        if (node.HasMember("MEMORY")) {
            auto mems = node["MEMORY"].GetArray();
            for (auto& m : mems) {
                std::string sn = sc_name + "." + m["NAME"].GetString();
                uint64_t mem_address = 0;
                if (m.HasMember("OFFSET"))
                    mem_address = getNumber(m["OFFSET"]);
                else
                    mem_address = getNumber(m["ADDRESS"]);
                uint64_t mem_size = (m.HasMember("SIZE") ? getNumber(m["SIZE"]) : 0);
                m_max_size = std::max(m_max_size, mem_address + mem_size);
                cci_set(broker, sn + ".target_socket.address", mem_address);
                cci_set(broker, sn + ".target_socket.size", mem_size);
                cci_set(broker, sn + ".target_socket.relative_addresses", true);
                cci_set(broker, sn + ".target_socket.priority", 0);
            }
        }
        if (node.HasMember("ADDRESS")) {
            uint64_t mod_size = 0;
            uint64_t mod_address = getNumber(node["ADDRESS"]);
            if (node.HasMember("SIZE")) mod_size = getNumber(node["SIZE"]);
            m_max_size = std::max(m_max_size, (mod_address + mod_size - m_base_address));
            cci_set(broker, sc_name + ".target_socket.address", mod_address);
            cci_set(broker, sc_name + ".target_socket.size", mod_size);
            cci_set(broker, sc_name + ".target_socket.relative_addresses", true);
            cci_set(broker, sc_name + ".router.lazy_init", true);
        }
        if (top) {
            cci_set(broker, sc_name + ".reg_router.target_socket.address", 0);
            cci_set(broker, sc_name + ".reg_router.target_socket.size", m_max_size);
            cci_set(broker, sc_name + ".reg_router.target_socket.priority", 1024);
            cci_set(broker, sc_name + ".reg_router.target_socket.relative_addresses", true);
            cci_set(broker, sc_name + ".reg_router.lazy_init", true);
        }
        return true;
    }

    uint64_t get_base_address() const { return m_base_address; }
    uint64_t get_size() const { return m_max_size; }
    uint64_t get_parent_module_address() { return m_parent_model_base_addr; }
};

class base_components
{
    SCP_LOGGER((), "json_module_base_components");

public:
    using reg_mem_initiator_type = decltype(std::declval<gs::router<>&>().initiator_socket);
    using storage_socket_type = tlm::tlm_initiator_socket<DEFAULT_TLM_BUSWIDTH, tlm::tlm_base_protocol_types, 0>;

    base_components(const std::string& name, json_zip_archive& jza, cci::cci_broker_handle broker)
        : m_router(std::make_unique<gs::router<>>("router"))
    {
        SCP_LOGGER_NAME().features[0] = "json_module_base_components";
        SCP_TRACE(())("base_components Constructor");
        broker.set_preset_cci_value(name + ".register_storage.lazy_init", cci::cci_value(true));
        m_storage = std::make_unique<gs::router<>>("register_storage");
        m_storage_endpoint = &m_storage->initiator_socket;
        const auto m_socket = std::string(m_storage->name()) + ".target_socket";
        broker.set_preset_cci_value(m_socket + ".address", cci::cci_value(0));
        broker.set_preset_cci_value(m_socket + ".size", cci::cci_value(jza.get_size()));
        broker.set_preset_cci_value(m_socket + ".relative_addresses", cci::cci_value(false));
    }

    bool uses_external_storage() { return !m_reset_loader && m_storage_endpoint->get_base_port().bind_count() != 0; }

    void init_storage(json_zip_archive& m_jza, cci::cci_broker_handle m_broker)
    {
        if (uses_external_storage()) {
            const auto m_base = m_jza.get_parent_module_address();
            const auto* m_model = m_storage->get_parent_object()->get_parent_object();
            // Platform variants may expose more registers than the embedded
            // model image. Forward the complete configured peripheral window.
            const auto m_size = m_model ? gs::cci_get_d<uint64_t>(m_broker,
                                                                  std::string(m_model->name()) + ".target_socket.size",
                                                                  m_jza.get_size())
                                        : m_jza.get_size();
            if (!m_size || m_base > std::numeric_limits<uint64_t>::max() - (m_size - 1))
                SCP_FATAL(()) << "Register storage address range overflows";
            // Shared storage uses absolute addresses throughout: registers,
            // callbacks and the storage router's fallback all see the same map.
            for (auto& m_address : m_register_addresses) {
                if (m_address.get_value() > std::numeric_limits<uint64_t>::max() - m_base)
                    SCP_FATAL(()) << "Register address overflows";
                m_address.set_value(m_address.get_value() + m_base);
            }
            m_broker.set_preset_cci_value(std::string(m_storage->name()) + ".target_socket.address",
                                          cci::cci_value(m_base));
            m_broker.set_preset_cci_value(std::string(m_storage->name()) + ".target_socket.size",
                                          cci::cci_value(m_size));
            m_broker.set_preset_cci_value(std::string(m_reg_router->name()) + ".target_socket.address",
                                          cci::cci_value(m_base));
            m_broker.set_preset_cci_value(std::string(m_reg_router->name()) + ".target_socket.size",
                                          cci::cci_value(m_size));
            m_broker.set_preset_cci_value(std::string(m_reg_router->name()) + ".target_socket.relative_addresses",
                                          cci::cci_value(false));
        } else {
            const auto m_loader = std::string(m_storage->get_parent_object()->name()) + ".reset_loader";
            m_broker.set_preset_cci_value(m_loader + ".target_socket.size", cci::cci_value(m_jza.get_size()));
            m_broker.set_preset_cci_value(m_loader + ".zipfile", cci::cci_value(m_jza.get_archive_name()));
            m_broker.set_preset_cci_value(m_loader + ".binary", cci::cci_value(m_jza.get_bin_file_name()));
            m_reset_loader = std::make_unique<gs::register_reset_loader>("reset_loader");
            m_reset_loader->set_archive(m_jza.get_zip_archive_ptr());
            // Bind the explicitly exposed socket, not its hierarchical child.
            m_storage_endpoint->bind(m_reset_loader->m_target_socket);
            // The loader is created at end of elaboration, after the socket's
            // normal port callback, so refresh the router initiator's binding.
            m_storage->initiator_socket.before_end_of_elaboration();
        }
        if (m_storage->initiator_socket.size() != 1) SCP_FATAL(()) << "Bind exactly one register storage endpoint";
        // All register storage traffic goes unchanged to this one endpoint.
        // Use our own aperture for discovery when a plain outer socket bound it.
        if (m_storage->get_bound_targets().empty()) m_storage->register_boundto(m_storage->target_socket.name());
    }
    void init_reg_router()
    {
        if (!m_reg_router) {
            m_reg_router = std::make_unique<gs::reg_router<>>("reg_router");
            m_reg_router->initiator_socket(m_storage->target_socket);
            m_router->initiator_socket(m_reg_router->target_socket);
        }
    }
    void reset(bool value)
    {
        if (m_reset_loader) m_reset_loader->m_reset->write(value);
    }

    std::unique_ptr<gs::router<>> m_router;
    std::unique_ptr<gs::reg_router<>> m_reg_router;
    std::unique_ptr<gs::router<>> m_storage;
    // The exposed model socket, or the router socket when no wrapper is used.
    storage_socket_type* m_storage_endpoint = nullptr;
    std::unique_ptr<gs::register_reset_loader> m_reset_loader;
    std::vector<cci::cci_param_typed_handle<uint64_t>> m_register_addresses;
};

class json_module_base : public virtual sc_core::sc_module
{
    SCP_LOGGER();

protected:
    json_zip_archive& m_jza;
    cci::cci_broker_handle m_broker;
    std::shared_ptr<base_components> m_sh_comp;
    sc_core::sc_vector<gs::gs_memory<>> memories;
    std::vector<std::string> m_memory_names;
    sc_core::sc_vector<json_module_base> sub_modules;
    uint32_t m_bound_regs_num;

protected:
    void before_end_of_elaboration() override
    {
        if (m_sh_comp->m_storage->get_parent_object() == this) m_sh_comp->init_storage(m_jza, m_broker);
        if (m_memory_names.empty()) return;
        // Binding, rather than a constructor flag, decides whether these RAM
        // regions belong to this model or to the platform's shared storage.
        if (!m_sh_comp->uses_external_storage()) {
            memories.init(m_memory_names.size(),
                          [this](const char*, size_t i) { return new gs::gs_memory<>(m_memory_names[i].c_str()); });
            for (auto& memory : memories) m_sh_comp->m_router->initiator_socket(memory.socket);
            // These targets are created after the router socket's normal
            // elaboration callback; include them in its dispatch interfaces.
            m_sh_comp->m_router->initiator_socket.before_end_of_elaboration();
        }
    }

    template <class T>
    void cci_set(std::string n, T value)
    {
        auto handle = m_broker.get_param_handle(n);
        if (handle.is_valid())
            handle.set_cci_value(cci::cci_value(value));
        else if (!m_broker.has_preset_value(n)) {
            m_broker.set_preset_cci_value(n, cci::cci_value(value));
        } else {
            SCP_FATAL(())("Trying to re-set a value? {}", n);
        }
    }

    template <typename T>
    T cci_get(std::string n)
    {
        T ret;
        if (!m_broker.get_preset_cci_value(n).template try_get<T>(ret)) {
            SCP_FATAL(()) << "Unable to get parameter " << n << "\nIs your .lua file up-to-date?";
        };
        m_broker.lock_preset_value(n);
        return ret;
    }

public:
    ~json_module_base() = default;

    json_module_base(sc_core::sc_module_name _name, json_zip_archive& jza,
                     const std::shared_ptr<base_components>& sh_comp = nullptr, rapidjson::Value* _node = nullptr,
                     std::string _path = "", bool top = true)
        : sc_core::sc_module(_name)
        , m_jza(jza)
        , m_broker(cci::cci_get_broker())
        , m_sh_comp(sh_comp)
        , m_bound_regs_num(0)
    {
        SCP_TRACE(())("Constructor of {}", sc_core::sc_module::name());
        std::string n = std::string(sc_core::sc_module::name());
        std::string module_path = _path.empty() ? jza.get_json_topname() : _path;
        rapidjson::Document json_doc;
        rapidjson::Value& node = _node ? *_node : jza.get_json(module_path + ".json", json_doc);

        if (!m_sh_comp) {
            m_sh_comp = std::make_shared<base_components>(std::string(sc_core::sc_module::name()), jza, m_broker);
        }
        if (node.HasMember("MEMORY")) {
            auto mems = node["MEMORY"].GetArray();
            for (auto& memory : mems) m_memory_names.emplace_back(memory["NAME"].GetString());
        }
        if (node.HasMember("MODULES")) {
            auto mods = node["MODULES"].GetArray();
            sub_modules.init(mods.Size(), [&, mods](const char* name, size_t n) -> json_module_base* {
                if (!mods[n].IsObject()) {
                    SCP_FATAL(())("JSON file for json_module_base must be fully self contained");
                }
                std::string mod_name = mods[n]["NAME"].GetString();
                mod_name.erase(remove_if(mod_name.begin(), mod_name.end(), isspace), mod_name.end());
                return new json_module_base(mod_name.c_str(), jza, m_sh_comp, &mods[n], module_path, false);
            });
        }
        if (top) {
            m_sh_comp->init_reg_router();
        }
    }

    template <class TYPE>
    void bind_reg(gs::gs_register<TYPE>& reg, uint32_t priority = 0)
    {
        std::string path = reg.get_path();
        std::string self_full_name = std::string(sc_core::sc_module::name());
        std::string self_name = self_full_name.substr(self_full_name.find_last_of(".") + 1);
        std::string parent = path.substr(self_name.length() + 1);
        if (parent == reg.get_regname()) {
            parent = "";
        } else {
            parent = parent.substr(0, parent.find_last_of("."));
        }
        SCP_TRACE(())
        ("Binding {} in {}", reg.get_regname(),
         std::string(sc_core::sc_module::name()) + ((!parent.empty()) ? "." + parent : ""));
        reg.initiator_socket.bind(m_sh_comp->m_storage->target_socket);
        std::string mod_address_str = std::string(sc_core::sc_module::name()) + "." +
                                      ((!parent.empty()) ? parent + "." : "") + "target_socket.address";
        std::string reg_target_socket_name = std::string(this->name()) + "." + ((!parent.empty()) ? parent + "." : "") +
                                             reg.get_regname() + ".target_socket";
        uint64_t mod_address = cci_get<uint64_t>(mod_address_str) - m_jza.get_base_address();
        std::string reg_address_str = reg_target_socket_name + ".address";
        uint64_t new_reg_offset = reg.get_offset() + mod_address;
        cci_set<uint64_t>(reg_address_str, new_reg_offset);
        m_sh_comp->m_register_addresses.emplace_back(m_broker.get_param_handle(reg_address_str));
        if constexpr (gs::is_gs_bank<TYPE>::value) {
            auto encode_dims = [](const std::vector<uint64_t>& values) {
                std::string result;
                for (size_t i = 0; i < values.size(); ++i) {
                    if (i != 0) result += ',';
                    result += std::to_string(values[i]);
                }
                return result;
            };
            cci_set<std::string>(reg_target_socket_name + ".dim_strides", encode_dims(reg.get_dim_strides()));
            cci_set<std::string>(reg_target_socket_name + ".dim_counts", encode_dims(reg.get_dim_counts()));
        }
        if (priority != 0) cci_set<uint32_t>(reg_target_socket_name + ".priority", priority);
        m_sh_comp->m_reg_router->initiator_socket.bind(reg);
        m_sh_comp->m_reg_router->rename_last(reg_target_socket_name);
        m_bound_regs_num++;
    }

    uint32_t get_num_of_bound_regs() const { return m_bound_regs_num; }

    void log_end_of_binding_msg(const std::string& gen_name)
    {
        SCP_DEBUG(()) << gen_name << ": Constructed and bound " << m_bound_regs_num << " registers.";
    }

    void reset(bool value) { m_sh_comp->reset(value); }
};

class json_module : public json_module_base
{
public:
    tlm_utils::multi_passthrough_target_socket<json_module, DEFAULT_TLM_BUSWIDTH> target_socket;
    using reg_mem_initiator_type = base_components::reg_mem_initiator_type;
    reg_mem_initiator_type& reg_mem_initiator;

    ~json_module() = default;

    json_module(sc_core::sc_module_name _name, json_zip_archive& jza)
        : json_module_base(_name, jza)
        , target_socket("target_socket")
        , reg_mem_initiator(m_sh_comp->m_storage->initiator_socket)
    {
        target_socket.bind(m_sh_comp->m_router->target_socket);
    }

    template <typename SOCKET>
    void bind_reg_mem_initiator(SOCKET& m_socket)
    {
        using m_storage_socket_type = tlm_utils::multi_passthrough_initiator_socket<gs::router<>>;
        static_cast<m_storage_socket_type&>(m_sh_comp->m_storage->initiator_socket).bind(m_socket);
        m_sh_comp->m_storage_endpoint = &m_socket;
    }
};

} // namespace gs

#define TXN(T) tlm::tlm_generic_payload &FIRST_ARG(T, _txn), sc_core::sc_time &delay

#endif // _REG_MODEL_MAKER_H
