/*
 * Copyright (c) 2023 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <cciutils.h>

using namespace cci;

/**
 * @brief Helper function to find a sc_object by fully qualified name
 *  throws SC_ERROR if nothing found.
 * @param m     current parent object (use null to start from the top)
 * @param name  name being searched for
 * @return sc_core::sc_object* return object if found
 */
sc_core::sc_object* gs::find_sc_obj(sc_core::sc_object* m, std::string name, bool test)
{
    if (m && name == m->name()) {
        return m;
    }

    std::vector<sc_core::sc_object*> children;
    if (m) {
        children = m->get_child_objects();
    } else {
        children = sc_core::sc_get_top_level_objects();
    }

    auto ip_it = std::find_if(begin(children), end(children), [&name](sc_core::sc_object* o) {
        return (name.compare(0, strlen(o->name()), o->name()) == 0) && find_sc_obj(o, name, true);
    });
    if (ip_it != end(children)) {
        return find_sc_obj(*ip_it, name);
    } else {
        if (!test) {
            if (m) {
                SCP_ERR("cciutils.find_sc_obj") << "Unable to find " << name << " in sc_object " << m->name();
            } else {
                SCP_ERR("cciutils.find_sc_obj") << "Unable to find " << name;
            }
        }
    }
    return nullptr;
}

/**
 * @brief return the leaf name of the given systemc hierarchical name
 *
 * @param name
 * @return std::string
 */
std::string gs::sc_cci_leaf_name(std::string name) { return name.substr(name.find_last_of(".") + 1); }

/**
 * @brief return a list of 'unconsumed' children from the given module name, can be used inside
 * or outside the hierarchy
 *
 * @param name
 * @return std::list<std::string>
 */
std::list<std::string> gs::sc_cci_children(sc_core::sc_module_name name)
{
    cci_broker_handle m_broker = (sc_core::sc_get_current_object())
                                     ? cci_get_broker()
                                     : cci_get_global_broker(cci_originator("gs__sc_cci_children"));
    return sc_cci_children(m_broker, std::string(name));
}

std::list<std::string> gs::sc_cci_children(cci::cci_broker_handle broker, const std::string& name)
{
    return sc_cci_children(sc_cci_values_with_prefix(broker, name + "."), name);
}

std::list<std::string> gs::sc_cci_children(const std::vector<std::pair<std::string, cci::cci_value>>& values,
                                           const std::string& name)
{
    std::list<std::string> children;
    const std::string prefix = name + ".";
    for (const auto& p : values) {
        if (p.first.compare(0, prefix.length(), prefix) == 0) {
            children.push_back(p.first.substr(prefix.length(), p.first.find(".", prefix.length()) - prefix.length()));
        }
    }
    children.sort();
    children.unique();
    return children;
}

std::vector<std::pair<std::string, cci::cci_value>> gs::sc_cci_values_with_prefix(
    cci::cci_broker_handle broker, const std::string& prefix,
    const std::function<bool(const std::pair<std::string, cci::cci_value>&)>& pred)
{
    std::vector<std::pair<std::string, cci_value>> values;
    for (auto& value : ConfigurableBroker::get_unconsumed_values_with_prefix(
             ConfigurableBroker::get_broker_interface(broker), prefix)) {
        if (!pred || pred(value)) {
            values.emplace_back(std::move(value));
        }
    }
    return values;
}

void gs::sc_cci_ignore_with_prefix(cci::cci_broker_handle broker, const std::string& prefix)
{
    ConfigurableBroker::ignore_unconsumed_values_with_prefix(ConfigurableBroker::get_broker_interface(broker), prefix);
}

// #pragma GCC diagnostic ignored "-Wunused-function"
/**
 * @brief return a list of 'unconsumed' items in the module matching the base name given, plus '_'
 * and a numeric value typically this would be a list of items from an sc_vector Can be used inside
 * or outside the heirarchy
 *
 * @param module_name : name of the module
 * @param list_name : base name of the list (e.g. name of the sc_vector)
 * @return std::list<std::string>
 */
std::list<std::string> gs::sc_cci_list_items(sc_core::sc_module_name module_name, std::string list_name)
{
    cci_broker_handle m_broker = (sc_core::sc_get_current_object())
                                     ? cci_get_broker()
                                     : cci_get_global_broker(cci_originator("gs__sc_cci_children"));
    std::string name = std::string(module_name) + "." + list_name;
    std::regex search(name + "_[0-9]+(\\.|$)");
    std::list<std::string> children;
    int l = strlen(module_name) + 1;
    auto uncon = m_broker.get_unconsumed_preset_values(
        [&search](const std::pair<std::string, cci::cci_value>& iv) { return std::regex_search(iv.first, search); });
    for (auto p : uncon) {
        std::smatch match;
        std::regex_search(p.first, match, search);
        children.push_back(p.first.substr(l, (match.length() - l) - (match.str().back() == '.' ? 1 : 0)));
    }
    children.sort();
    children.unique();
    return children;
}

std::string gs::get_parent_name(sc_core::sc_module_name n)
{
    std::string name(n);
    auto pos = name.find_last_of('.');
    if (pos != std::string::npos) {
        return name.substr(0, pos);
    }
    return "";
}

cci::cci_value gs::cci_get(cci::cci_broker_handle broker, std::string name)
{
    auto h = broker.get_param_handle(name);
    cci_clear_unused(broker, name);
    if (h.is_valid()) {
        return h.get_cci_value();
    } else {
        broker.lock_preset_value(name);
        return broker.get_preset_cci_value(name);
    }
}

void gs::cci_clear_unused(cci::cci_broker_handle broker, std::string name)
{
    HelpSingleton::GetInstance()->clear_unused(name);
}

/* handle static list for CCI parameter pre-registration */
#include <module_factory_registery.h>

std::vector<std::function<cci::cci_param<gs::cci_constructor_vl>*()>>* gs::ModuleFactory::GetAvailableModuleList()
{
    static std::vector<std::function<cci::cci_param<gs::cci_constructor_vl>*()>> list;
    return &list;
}

gs::HelpSingleton* gs::HelpSingleton::pHelpSingleton = NULL;

gs::HelpSingleton::HelpSingleton(): sc_core::sc_module(sc_core::sc_module_name("help_singleton")) {}

gs::HelpSingleton* gs::HelpSingleton::GetInstance()
{
    if (pHelpSingleton == NULL) {
        pHelpSingleton = new HelpSingleton();
    }
    return pHelpSingleton;
}