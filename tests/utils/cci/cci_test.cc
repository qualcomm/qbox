/*
 * Copyright (c) 2022 Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: GreenSocs 2022
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <systemc>

#include <cci_configuration>
#include <gmock/gmock.h>
#include <libgsutils.h>
#include <argparser.h>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <systemc>
#include <scp/report.h>

// global for test
int set_value = 0;
gs::ConfigurableBroker* test_broker = nullptr;
/*
 * Module with a structural param
 */
class IrqCtrl : public sc_core::sc_module
{
private:
public:
    cci::cci_param<int, cci::CCI_IMMUTABLE_PARAM> m_irqs;
    IrqCtrl(const sc_core::sc_module_name& n, int n_irq = 0): m_irqs("irqs", n_irq)
    {
        set_value = m_irqs;
        SCP_INFO(SCMOD) << "Number of IRQs " << m_irqs;
        if (::scp::get_log_verbosity(SCMOD) >= sc_core::SC_LOW) {
            EXPECT_NE(m_irqs, 99); // the 3rd (99) should be disable on the command line
            SCP_INFO(SCMOD) << "Report test output";
        } else {
            EXPECT_EQ(m_irqs, 42);
        }
    }
};

class ReexposedPresetParamModule : public sc_core::sc_module
{
public:
    cci::cci_param<int> value;

    ReexposedPresetParamModule(const sc_core::sc_module_name& n): sc_core::sc_module(n), value("value", 0) {}
};

/*
 * Module with a broker of its own. <name>.local and <name>.sub.local are kept in this broker, everything else
 * goes to the parent broker.
 */
class ChildBrokerModule : public sc_core::sc_module
{
public:
    gs::ConfigurableBroker m_broker;

    ChildBrokerModule(const sc_core::sc_module_name& n)
        : sc_core::sc_module(n), m_broker({ { "local", cci::cci_value(1) }, { "sub.local", cci::cci_value(2) } })
    {
    }
};

/*
 * Well behaved 'top level' that keeps it's param's private
 */
class TopLevel : public sc_core::sc_module
{
protected:
    gs::ConfigurableBroker m_priv_broker;
    IrqCtrl m_ctrl;

public:
    TopLevel(const sc_core::sc_module_name& n)
        : m_priv_broker({ { "MyCtrl.irqs", cci::cci_value() } }), m_ctrl("MyCtrl", 64)
    {
    }
    // Add irqs to the list so it is not exported, but take it's value from the passed value
};

/*
 * badly behaved module, that sets the structural param but does not
 * capture it in a private ebroker
 */
class TopLevelTwo : public sc_core::sc_module
{
protected:
    gs::ConfigurableBroker m_priv_broker;
    IrqCtrl m_ctrl;

public:
    TopLevelTwo(const sc_core::sc_module_name& n): m_priv_broker({ {} }), m_ctrl("MyCtrl", 64) {}
};

/*
 * reasonably behaved module, that uses 'standard' configuration
 * NB this is broken on the released version of CCI
 */
class TopLevelThree : public sc_core::sc_module
{
protected:
    gs::ConfigurableBroker m_priv_broker;
    IrqCtrl m_ctrl;

public:
    TopLevelThree(const sc_core::sc_module_name& n)
        : m_priv_broker({ { "MyCtrl.irqs", cci::cci_value(42) } }), m_ctrl("MyCtrl")
    {
    }
};
TopLevel* top_level1;
TopLevelTwo* top_level2;
TopLevelThree* top_level3;
int sc_main(int argc, char* argv[])
{
    std::cout << "Test Start\nstd::cout print\n";
    SCP_INFO("main") << "SCP_INFO(\"main\") prior to logging_guard";
    scp::LoggingGuard logging_guard(scp::LogConfig()
                                        .logAsync(false)
                                        .printSimTime(false)
                                        .logLevel(scp::log::DBGTRACE) // set log level to DBGTRACE = TRACEALL
                                        .msgTypeFieldWidth(50));      // make the msg type column a bit tighter
    SCP_INFO("main") << "SCP_INFO(\"main\") between logging_guard and broker construction (Causes "
                        "ERROR which is caught)";
    gs::ConfigurableBroker m_broker{};
    SCP_INFO("main") << "SCP_INFO(\"main\") after broker construction";

    test_broker = &m_broker;

    cci::cci_originator m_originator("MyConfigTool");
    auto broker_h = m_broker.create_broker_handle(m_originator);
    ArgParser ap{ broker_h, argc, argv };
    m_broker.set_preset_cci_value("MyTop.MyCtrl.irqs", cci::cci_value(cci::cci_value::from_json("100")), m_originator);
    m_broker.set_preset_cci_value("MyTopTwo.MyCtrl.irqs", cci::cci_value(cci::cci_value::from_json("200")),
                                  m_originator);
    m_broker.set_preset_cci_value("MyTopThree.MyCtrl.irqs", cci::cci_value(cci::cci_value::from_json("300")),
                                  m_originator);

    testing::InitGoogleTest(&argc, argv);
    int status = RUN_ALL_TESTS();

    sc_start(1, sc_core::SC_NS);

    auto params = m_broker.get_param_handles(m_originator);
    for (auto v : params) {
        SCP_INFO("sc_main") << "config value: " << v.name() << " : " << v.get_cci_value();
    }

    auto uncon = m_broker.get_unconsumed_preset_values();
    for (auto v : uncon) {
        SCP_INFO("sc_main") << "Unconsumed config value: " << v.first << " : " << v.second;
    }

    return status;
}

TEST(ccitest, one)
{
    top_level1 = new TopLevel("MyTop");
    EXPECT_EQ(set_value, 64);
}
TEST(ccitest, two)
{
    top_level2 = new TopLevelTwo("MyTopTwo");
    EXPECT_EQ(set_value, 200);
}
TEST(ccitest, three)
{
    top_level3 = new TopLevelThree("MyTopThree");
    EXPECT_EQ(set_value, 42);
}

TEST(ccitest, locked_preset_value_is_not_cached)
{
    const std::string name = "locked_preset_value";
    cci::cci_originator originator("locked_preset_value_test");

    test_broker->set_preset_cci_value(name, cci::cci_value(1), originator);
    test_broker->lock_preset_value(name);
    EXPECT_THROW(test_broker->set_preset_cci_value(name, cci::cci_value(2), originator), sc_core::sc_report);

    auto values = test_broker->get_unconsumed_preset_values(
        [&name](const cci::cci_name_value_pair& value) { return value.first == name; });
    ASSERT_EQ(std::distance(values.begin(), values.end()), 1);
    EXPECT_EQ(values.begin()->second.get_int(), 1);
}

TEST(ccitest, filtered_unconsumed_values_evaluate_predicate_once)
{
    const std::string name = "stateful_filtered_preset_value";
    cci::cci_originator originator("stateful_filtered_preset_value_test");
    test_broker->set_preset_cci_value(name, cci::cci_value(1), originator);

    unsigned int predicate_calls = 0;
    auto values = test_broker->get_unconsumed_preset_values(
        [&predicate_calls, &name](const cci::cci_name_value_pair& value) {
            if (value.first != name) {
                return false;
            }
            return ++predicate_calls == 1;
        });

    ASSERT_EQ(std::distance(values.begin(), values.end()), 1);
    EXPECT_EQ(predicate_calls, 1);
}

TEST(ccitest, reexposed_preset_value_keeps_cached_value)
{
    const std::string name = "reexposed_preset_value.value";
    cci::cci_originator originator("reexposed_preset_value_test");
    test_broker->set_preset_cci_value(name, cci::cci_value(42), originator);

    {
        auto param_module = std::make_unique<ReexposedPresetParamModule>("reexposed_preset_value");
        EXPECT_EQ(param_module->value.get_value(), 42);
    }

    auto values = test_broker->get_unconsumed_preset_values(
        [&name](const cci::cci_name_value_pair& value) { return value.first == name; });
    ASSERT_EQ(std::distance(values.begin(), values.end()), 1);
    EXPECT_EQ(values.begin()->second.get_int(), 42);
}

/*
 * Tests of the ranged access to unconsumed values.
 *
 * Every test uses its own name prefix, so that it neither sees nor disturbs what the other tests leave in the
 * global broker. Per module <name>, the presets are
 *   <name>.local          = 1  (child broker)
 *   <name>.sub.local      = 2  (child broker)
 *   <name>.parent         = 3  (global broker)
 *   <name>.sub.parent     = 4  (global broker)
 *   <name>_other.parent   = 5  (global broker, shares the text of the prefix, but is not below <name>.)
 */
static ChildBrokerModule* make_child_broker_module(const std::string& name)
{
    cci::cci_originator originator(name + "_test");
    test_broker->set_preset_cci_value(name + ".parent", cci::cci_value(3), originator);
    test_broker->set_preset_cci_value(name + ".sub.parent", cci::cci_value(4), originator);
    test_broker->set_preset_cci_value(name + "_other.parent", cci::cci_value(5), originator);
    // Never deleted, like the modules above: a ConfigurableBroker does not unregister itself, so the next module
    // created after its destruction would find the stale broker as its parent
    return new ChildBrokerModule(name.c_str());
}

// name -> integer value, relative to the module name, to be able to compare two different modules
static std::map<std::string, int> relative_int_values(const std::vector<cci::cci_name_value_pair>& values,
                                                      const std::string& module_name)
{
    std::map<std::string, int> result;
    for (const auto& value : values) {
        EXPECT_EQ(value.first.compare(0, module_name.length(), module_name), 0) << value.first;
        result[value.first.substr(module_name.length())] = value.second.get_int();
    }
    return result;
}

TEST(ccitest, unconsumed_values_with_prefix_cover_broker_and_parent)
{
    const std::string name = "prefix_values_mod";
    auto mod = make_child_broker_module(name);

    auto values = gs::ConfigurableBroker::get_unconsumed_values_with_prefix(mod->m_broker, name + ".");
    EXPECT_THAT(relative_int_values(values, name),
                testing::UnorderedElementsAre(testing::Pair(".local", 1), testing::Pair(".sub.local", 2),
                                              testing::Pair(".parent", 3), testing::Pair(".sub.parent", 4)));

    values = gs::ConfigurableBroker::get_unconsumed_values_with_prefix(mod->m_broker, name + ".sub.");
    EXPECT_THAT(relative_int_values(values, name),
                testing::UnorderedElementsAre(testing::Pair(".sub.local", 2), testing::Pair(".sub.parent", 4)));
}

TEST(ccitest, ignore_unconsumed_values_with_prefix_covers_broker_and_parent)
{
    const std::string name = "ignore_prefix_mod";
    auto mod = make_child_broker_module(name);

    gs::ConfigurableBroker::ignore_unconsumed_values_with_prefix(mod->m_broker, name + ".sub.");
    auto values = gs::ConfigurableBroker::get_unconsumed_values_with_prefix(mod->m_broker, name);
    EXPECT_THAT(relative_int_values(values, name),
                testing::UnorderedElementsAre(testing::Pair(".local", 1), testing::Pair(".parent", 3),
                                              testing::Pair("_other.parent", 5)));

    // names that merely start with the same text are kept, the global broker was updated too
    gs::ConfigurableBroker::ignore_unconsumed_values_with_prefix(mod->m_broker, name + ".");
    values = gs::ConfigurableBroker::get_unconsumed_values_with_prefix(mod->m_broker, name);
    EXPECT_THAT(relative_int_values(values, name), testing::UnorderedElementsAre(testing::Pair("_other.parent", 5)));
    values = gs::ConfigurableBroker::get_unconsumed_values_with_prefix(*test_broker, name);
    EXPECT_THAT(relative_int_values(values, name), testing::UnorderedElementsAre(testing::Pair("_other.parent", 5)));
}

TEST(ccitest, ignore_unconsumed_values_with_prefix_is_equivalent_to_a_predicate)
{
    const std::string by_prefix = "ignore_equiv_prefix_mod";
    const std::string by_predicate = "ignore_equiv_pred_mod";
    auto mod_prefix = make_child_broker_module(by_prefix);
    auto mod_predicate = make_child_broker_module(by_predicate);

    // a prefix without the trailing '.' on purpose, so that <name>_other is part of what is ignored
    const std::string ignored_suffix = ".sub";
    gs::ConfigurableBroker::ignore_unconsumed_values_with_prefix(mod_prefix->m_broker, by_prefix + ignored_suffix);
    mod_predicate->m_broker.ignore_unconsumed_preset_values(
        [&](const cci::cci_name_value_pair& value) { return value.first.find(by_predicate + ignored_suffix) == 0; });

    auto remaining_by_prefix = mod_prefix->m_broker.get_unconsumed_preset_values(
        [&](const cci::cci_name_value_pair& value) { return value.first.find(by_prefix) == 0; });
    auto remaining_by_predicate = mod_predicate->m_broker.get_unconsumed_preset_values(
        [&](const cci::cci_name_value_pair& value) { return value.first.find(by_predicate) == 0; });
    EXPECT_EQ(relative_int_values({ remaining_by_prefix.begin(), remaining_by_prefix.end() }, by_prefix),
              relative_int_values({ remaining_by_predicate.begin(), remaining_by_predicate.end() }, by_predicate));
    EXPECT_THAT(relative_int_values({ remaining_by_prefix.begin(), remaining_by_prefix.end() }, by_prefix),
                testing::UnorderedElementsAre(testing::Pair(".local", 1), testing::Pair(".parent", 3),
                                              testing::Pair("_other.parent", 5)));
}

TEST(ccitest, broker_handle_helpers_use_the_ranged_access)
{
    const std::string name = "handle_helpers_mod";
    auto mod = make_child_broker_module(name);
    auto handle = mod->m_broker.create_broker_handle(cci::cci_originator("handle_helpers_test"));

    auto with_prefix = gs::sc_cci_values_with_prefix(handle, name + ".sub.");
    EXPECT_EQ(with_prefix.size(), 2);

    gs::sc_cci_ignore_with_prefix(handle, name + ".sub.");
    EXPECT_EQ(gs::sc_cci_values_with_prefix(handle, name + ".sub.").size(), 0);
    EXPECT_EQ(gs::sc_cci_values_with_prefix(handle, name + ".").size(), 2); // local and parent
}

TEST(ccitest, ignore_unconsumed_values_with_prefix_works_for_other_brokers)
{
    cci_utils::consuming_broker plain("plain_broker");
    cci::cci_originator originator("plain_broker_test");
    plain.set_preset_cci_value("plain_ignore.a", cci::cci_value(1), originator);
    plain.set_preset_cci_value("plain_ignore.b", cci::cci_value(2), originator);
    plain.set_preset_cci_value("plain_keep.a", cci::cci_value(3), originator);

    EXPECT_EQ(gs::ConfigurableBroker::get_unconsumed_values_with_prefix(plain, "plain_ignore.").size(), 2);

    {
        // The broker keeps the filter, so it must not depend on the argument that is passed
        std::string prefix = std::string("plain_ignore") + ".";
        gs::ConfigurableBroker::ignore_unconsumed_values_with_prefix(plain, prefix);
        prefix.assign(prefix.size(), 'x');
    }

    auto remaining = plain.get_unconsumed_preset_values();
    ASSERT_EQ(remaining.size(), 1);
    EXPECT_EQ(remaining[0].first, "plain_keep.a");
}
