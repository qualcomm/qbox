/*
 * Copyright (c) 2026 Qualcomm Innovation Center, Inc. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * Numbers read from a Lua file by LuaFile_Tool (luautils.cc), see numbers.lua.
 *
 * The type Lua gives a number is kept: a Lua integer (64 bit) is an integer in the configuration, a
 * Lua float is a double, whatever its value. Nothing is guessed from the value, so `8 / 2` (the float
 * 4.0) is a double and `8 // 2` (the integer 4) is an integer.
 *
 * Integers used to be read as a double, which has 53 bits of mantissa, so integers above 2^53 were
 * silently rounded (0x1122334455667788 became 0x1122334455667800).
 */

#include <systemc>

#include <gtest/gtest.h>
#include <scp/report.h>
#include <cci_configuration>
#include <cciutils.h>
#include <luafile_tool.h>

#include <cstdint>
#include <string>

#ifndef LUA_NUMBERS_FILE
#error "LUA_NUMBERS_FILE must be the path of numbers.lua"
#endif

namespace {

// the broker the Lua file was read into, owned by sc_main
cci::cci_broker_handle* g_broker = nullptr;

cci::cci_value get(const std::string& name)
{
    EXPECT_TRUE(g_broker->has_preset_value(name)) << name << " was not set from the Lua file";
    return g_broker->get_preset_cci_value(name);
}

uint64_t get_u64(const std::string& name)
{
    cci::cci_value v = get(name);
    EXPECT_TRUE(v.is_uint64()) << name << " = " << v.to_json();
    return v.is_uint64() ? v.get_uint64() : 0;
}

int64_t get_i64(const std::string& name)
{
    cci::cci_value v = get(name);
    EXPECT_TRUE(v.is_int64()) << name << " = " << v.to_json();
    return v.is_int64() ? v.get_int64() : 0;
}

double get_double(const std::string& name)
{
    cci::cci_value v = get(name);
    EXPECT_TRUE(v.is_double()) << name << " = " << v.to_json();
    // a float is never an integer, even if its value is whole
    EXPECT_FALSE(v.is_int64() || v.is_uint64()) << name << " = " << v.to_json();
    return v.is_double() ? v.get_double() : 0.0;
}

} // namespace

TEST(luautils_numbers, integer_above_2_pow_53_is_exact)
{
    // all of these need more than 53 bits
    EXPECT_EQ(get_u64("big_hex"), 0x1122334455667788ull);
    EXPECT_EQ(get_u64("big_dec"), 0x1122334455667788ull);
    EXPECT_EQ(get_u64("first_inexact"), 9007199254740993ull);
    EXPECT_EQ(get_u64("max_i64"), 0x7fffffffffffffffull);
}

TEST(luautils_numbers, nested_table) { EXPECT_EQ(get_u64("blk.regs.reset"), 0x1122334455667788ull); }

TEST(luautils_numbers, small_and_negative_integers)
{
    EXPECT_EQ(get_u64("small"), 42u);
    EXPECT_EQ(get_i64("negative"), -42);
    EXPECT_EQ(get_i64("min_i64"), INT64_MIN);
    EXPECT_EQ(get_i64("big_negative"), -0x1122334455667788ll);
}

TEST(luautils_numbers, floats_are_doubles)
{
    // Whole or not, a Lua float stays a double. `^`, exponents and decimal points give floats.
    EXPECT_DOUBLE_EQ(get_double("float_integral"), 4294967296.0);
    EXPECT_DOUBLE_EQ(get_double("float_exp"), 1000.0);
    EXPECT_DOUBLE_EQ(get_double("float_point"), 4.0);
    EXPECT_DOUBLE_EQ(get_double("fraction"), 1.5);
}

TEST(luautils_numbers, division)
{
    // `/` always gives a float, even for a whole result (8 / 2 is 4.0)
    EXPECT_DOUBLE_EQ(get_double("div_float"), 4.0);
    EXPECT_DOUBLE_EQ(get_double("div_fraction"), 3.5);

    // `//` is the floor division, integer operands give an integer
    EXPECT_EQ(get_u64("idiv"), 4u);
    EXPECT_EQ(get_u64("idiv_floor"), 3u);
    EXPECT_EQ(get_i64("idiv_negative"), -4); // rounded down, not towards zero
    // a float operand gives a float
    EXPECT_DOUBLE_EQ(get_double("idiv_float"), 3.0);

    // Above 2^53 `//` is exact, `/` goes through a double and rounds.
    const uint64_t big = 0x1122334455667788ull;
    EXPECT_EQ(get_u64("idiv_big"), big / 2);
    EXPECT_DOUBLE_EQ(get_double("div_big"), static_cast<double>(big) / 2);
    EXPECT_NE(static_cast<uint64_t>(get_double("div_big")), get_u64("idiv_big"));
}

TEST(luautils_numbers, hex_literals_wrap_in_lua)
{
    // Lua wraps 0xffffffffffffffff to the integer -1, nothing to do with the conversion
    EXPECT_EQ(get_i64("wrapped"), -1);
}

int sc_main(int argc, char* argv[])
{
    scp::LoggingGuard logging_guard(scp::LogConfig().logAsync(false).logLevel(scp::log::DBGTRACE));

    gs::ConfigurableBroker m_broker{};
    cci::cci_originator orig{ "sc_main" };
    cci::cci_broker_handle broker_h = m_broker.create_broker_handle(orig);
    g_broker = &broker_h;

    gs::LuaFile_Tool lua;
    if (lua.config(broker_h, LUA_NUMBERS_FILE) < 0) {
        std::cerr << "Failed to read " << LUA_NUMBERS_FILE << std::endl;
        return 1;
    }

    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
