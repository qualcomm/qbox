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
 *
 * A Lua integer is signed, but a CCI value is either signed or unsigned and a parameter only reads
 * the one it has the type of. So an integer is stored as its unsigned bit pattern (a uint64, a
 * negative integer becomes a value with bit 63 set), which a uint64_t parameter reads, and so does a
 * signed one as long as the value is not negative. i64() marks a signed integer, which is stored as
 * an int64.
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

bool get_bool(const std::string& name)
{
    cci::cci_value v = get(name);
    EXPECT_TRUE(v.is_bool()) << name << " = " << v.to_json();
    return v.is_bool() ? v.get_bool() : false;
}

double get_double(const std::string& name)
{
    cci::cci_value v = get(name);
    EXPECT_TRUE(v.is_double()) << name << " = " << v.to_json();
    // a float is never an integer, even if its value is whole
    EXPECT_FALSE(v.is_int64() || v.is_uint64()) << name << " = " << v.to_json();
    return v.is_double() ? v.get_double() : 0.0;
}

// the value a parameter of type T gets from the preset of that name (throws if it can't read it)
template <typename T>
T param_value(const std::string& name)
{
    cci::cci_param<T> param(name, T{}, *g_broker, "", cci::CCI_ABSOLUTE_NAME, cci::cci_originator("lua_numbers_test"));
    return param.get_value();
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

TEST(luautils_numbers, integers_are_stored_as_uint64)
{
    EXPECT_EQ(get_u64("small"), 42u);

    // a negative integer is its unsigned bit pattern: a uint64 with bit 63 set, not an int64
    EXPECT_EQ(get_u64("negative"), 0xffffffffffffffd6ull);
    EXPECT_EQ(get_u64("min_i64"), 0x8000000000000000ull);
    EXPECT_EQ(get_u64("big_negative"), static_cast<uint64_t>(-0x1122334455667788ll));
    for (const char* n : { "negative", "min_i64", "big_negative" }) {
        EXPECT_FALSE(get(n).is_int64()) << n << " = " << get(n).to_json();
    }

    // below 2^63 the value is a signed integer too
    EXPECT_EQ(get_i64("small"), 42);
    EXPECT_EQ(get_i64("max_i64"), INT64_MAX);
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
    EXPECT_EQ(get_u64("idiv_negative"), static_cast<uint64_t>(-4ll)); // rounded down, not towards zero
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
    // Lua wraps 0xffffffffffffffff to the integer -1, which is the bit pattern read back here: a
    // uint64_t parameter can be set from it without a marker
    EXPECT_EQ(get_u64("wrapped"), 0xffffffffffffffffull);
    EXPECT_FALSE(get("wrapped").is_int64());
}

TEST(luautils_numbers, get_gives_the_bit_pattern_of_an_unsigned_value)
{
    // get_in_big is an uint64 above INT64_MAX: GET() gives the Lua integer with the same bits (-1) ...
    EXPECT_EQ(get("get_big_type").get_string(), "integer");
    EXPECT_TRUE(get_bool("get_big_value"));
    // ... which is stored back as the same uint64
    EXPECT_EQ(get_u64("get_big"), 0xffffffffffffffffull);

    EXPECT_EQ(get("get_small_type").get_string(), "integer");
    EXPECT_EQ(get_u64("get_small"), 0x7fffffffffffffffull);
}

TEST(luautils_numbers, i64_marks_a_signed_integer)
{
    // an int64 in the configuration, not a uint64 with bit 63 set
    for (const char* n : { "i64_negative", "i64_min", "i64_string" }) {
        EXPECT_TRUE(get(n).is_int64()) << n << " = " << get(n).to_json();
        EXPECT_FALSE(get(n).is_uint64()) << n << " = " << get(n).to_json();
    }

    EXPECT_EQ(get_i64("i64_negative"), -42);
    EXPECT_EQ(get_i64("i64_min"), INT64_MIN);
    EXPECT_EQ(get_i64("i64_string"), -16);

    // not negative: it is an unsigned integer too
    EXPECT_EQ(get_i64("i64_small"), 42);
    EXPECT_EQ(get_u64("i64_small"), 42u);
}

TEST(luautils_numbers, i64_arithmetic)
{
    // Lua's own operators on the integer inside, the result stays an i64
    EXPECT_EQ(get_i64("i64_add"), -2);
    EXPECT_EQ(get_i64("i64_add_lhs"), -2);
    EXPECT_EQ(get_i64("i64_sub_wrap"), INT64_MAX);
    EXPECT_EQ(get_i64("i64_mul"), -42);
    EXPECT_EQ(get_i64("i64_idiv"), -4); // rounded down, not towards zero
    EXPECT_EQ(get_i64("i64_mod"), 2);   // the sign of the divisor
    EXPECT_EQ(get_i64("i64_and"), 0xff00);
    EXPECT_EQ(get_i64("i64_or"), -0x7fffffffffffffffll);
    EXPECT_EQ(get_i64("i64_xor"), ~0xffll);
    EXPECT_EQ(get_i64("i64_shl"), INT64_MIN);
    EXPECT_EQ(get_i64("i64_shr"), 1); // logical shift, like Lua's
    EXPECT_EQ(get_i64("i64_neg"), -5);
    EXPECT_EQ(get_i64("i64_bnot"), -1);

    // a float result is a float, as it is in Lua
    EXPECT_DOUBLE_EQ(get_double("i64_div"), -3.5);
    EXPECT_DOUBLE_EQ(get_double("i64_pow"), 8.0);
    EXPECT_DOUBLE_EQ(get_double("i64_add_float"), 1.5);
}

TEST(luautils_numbers, i64_comparison)
{
    EXPECT_TRUE(get_bool("i64_lt"));
    EXPECT_TRUE(get_bool("i64_le"));
    EXPECT_TRUE(get_bool("i64_gt"));
    EXPECT_TRUE(get_bool("i64_eq"));
    EXPECT_TRUE(get_bool("i64_ne"));
    EXPECT_FALSE(get_bool("i64_eq_integer"));
}

TEST(luautils_numbers, i64_in_tables)
{
    EXPECT_EQ(get_i64("i64_blk.regs.offset"), -8);
    // Lua tables are 1-based, the keys are 0-based
    EXPECT_EQ(get_i64("i64_list.0"), -1);
    EXPECT_EQ(get_i64("i64_list.1"), 1);
}

TEST(luautils_numbers, get_gives_an_i64_for_a_negative_value)
{
    // get_in_neg is an int64 below 0: GET() gives an i64, so that it is written back as a signed
    // integer (a plain Lua integer would be stored as an uint64)
    EXPECT_EQ(get("get_neg_type").get_string(), "userdata");
    EXPECT_EQ(get_i64("get_neg"), -5);
    EXPECT_FALSE(get("get_neg").is_uint64());
    EXPECT_EQ(get_i64("get_neg_add"), -4);
    // the same for a value that was set as an int
    EXPECT_EQ(get_i64("get_neg_int"), -3);
}

TEST(luautils_numbers, get_gives_a_plain_integer_for_a_non_negative_signed_preset)
{
    // A preset has no parameter, so GET() can't know whether a value that is not negative was meant to
    // be signed: a signed type that holds a non-negative value is read as an unsigned integer too.
    // Nothing may fall through to the "type not supported" abort.
    EXPECT_EQ(get("get_pos_i64_type").get_string(), "integer");
    EXPECT_EQ(get_u64("get_pos_i64"), 5u);
    EXPECT_EQ(get("get_pos_int_type").get_string(), "integer");
    EXPECT_EQ(get_u64("get_pos_int"), 6u);
    EXPECT_EQ(get("get_pos_i64_max_type").get_string(), "integer");
    EXPECT_EQ(get_u64("get_pos_i64_max"), static_cast<uint64_t>(INT64_MAX));
    // the stored value is the same unsigned integer, so a signed parameter still reads it
    EXPECT_EQ(param_value<int64_t>("get_pos_i64"), 5);
}

TEST(luautils_numbers, get_gives_an_i64_for_the_value_of_a_signed_parameter)
{
    // signed parameters: an i64 whether the value is negative or not (the value alone can't tell)
    EXPECT_EQ(get("p_int_type").get_string(), "userdata");
    EXPECT_EQ(get_i64("p_int"), 7);
    EXPECT_EQ(get("p_i64_type").get_string(), "userdata");
    EXPECT_EQ(get_i64("p_i64"), -9);
    EXPECT_FALSE(get("p_i64").is_uint64());
    EXPECT_EQ(get_i64("p_i64_add"), -8);
    EXPECT_EQ(get("p_long_type").get_string(), "userdata");

    // sc_int<N> and sc_bigint<N> are not recognized as signed types: only a negative value is an i64
    EXPECT_EQ(get("p_sc_int_type").get_string(), "integer");
    EXPECT_EQ(get("p_sc_bigint_type").get_string(), "userdata");

    // unsigned parameters: a plain integer, the bit pattern above 2^63 - 1
    EXPECT_EQ(get("p_uint_type").get_string(), "integer");
    EXPECT_EQ(get("p_sc_uint_type").get_string(), "integer");
    EXPECT_EQ(get_u64("p_uint"), 5u);
    EXPECT_EQ(get("p_u64_type").get_string(), "integer");
    EXPECT_EQ(get_u64("p_u64"), 0x100000000ull);
    EXPECT_EQ(get("p_u64_max_type").get_string(), "integer");
    EXPECT_EQ(get_u64("p_u64_max"), 0xffffffffffffffffull);
}

TEST(luautils_numbers, parameter_reads_the_stored_value)
{
    // uint64_t: any plain integer, whether it has bit 63 set or not (no marker needed)
    EXPECT_EQ(param_value<uint64_t>("wrapped"), 0xffffffffffffffffull);
    EXPECT_EQ(param_value<uint64_t>("min_i64"), 0x8000000000000000ull);
    EXPECT_EQ(param_value<uint64_t>("big_hex"), 0x1122334455667788ull);

    // a signed parameter reads a plain integer if it is not negative ...
    EXPECT_EQ(param_value<int>("small"), 42);
    EXPECT_EQ(param_value<int64_t>("max_i64"), INT64_MAX);
    // ... and an i64 whatever its sign
    EXPECT_EQ(param_value<int>("i64_negative"), -42);
    EXPECT_EQ(param_value<int64_t>("i64_negative"), -42);
    EXPECT_EQ(param_value<int64_t>("i64_min"), INT64_MIN);
    EXPECT_EQ(param_value<int64_t>("get_neg"), -5);
    EXPECT_DOUBLE_EQ(param_value<double>("i64_negative"), -42.0);
    EXPECT_EQ(param_value<int64_t>("i64_small"), 42);
    EXPECT_EQ(param_value<uint64_t>("i64_small"), 42u);
}

TEST(luautils_numbers, parameter_needs_the_right_signedness)
{
    // a plain negative integer is the bit pattern of an unsigned value: a signed parameter can't read it
    EXPECT_THROW(param_value<int>("negative"), sc_core::sc_report);
    EXPECT_THROW(param_value<int64_t>("wrapped"), sc_core::sc_report);
    // and an unsigned parameter can't read a signed negative value
    EXPECT_THROW(param_value<uint64_t>("i64_negative"), sc_core::sc_report);
    EXPECT_THROW(param_value<uint64_t>("get_neg"), sc_core::sc_report);
}

int sc_main(int argc, char* argv[])
{
    scp::LoggingGuard logging_guard(scp::LogConfig().logAsync(false).logLevel(scp::log::DBGTRACE));

    gs::ConfigurableBroker m_broker{};
    cci::cci_originator orig{ "sc_main" };
    cci::cci_broker_handle broker_h = m_broker.create_broker_handle(orig);
    g_broker = &broker_h;

    // read by GET() in numbers.lua
    broker_h.set_preset_cci_value("get_in_big", cci::cci_value(static_cast<uint64_t>(0xffffffffffffffffull)));
    broker_h.set_preset_cci_value("get_in_small", cci::cci_value(static_cast<uint64_t>(0x7fffffffffffffffull)));
    broker_h.set_preset_cci_value("get_in_neg", cci::cci_value(static_cast<int64_t>(-5)));
    broker_h.set_preset_cci_value("get_in_neg_int", cci::cci_value(-3));
    // not negative, but set as a signed type
    broker_h.set_preset_cci_value("get_in_pos_i64", cci::cci_value(static_cast<int64_t>(5)));
    broker_h.set_preset_cci_value("get_in_pos_int", cci::cci_value(6));
    broker_h.set_preset_cci_value("get_in_pos_i64_max", cci::cci_value(static_cast<int64_t>(INT64_MAX)));

    // read by GET() in numbers.lua: the type of a parameter tells if its value is signed
    const cci::cci_originator param_orig("sc_main");
    cci::cci_param<int> p_int("p_int", 7, broker_h, "", cci::CCI_ABSOLUTE_NAME, param_orig);
    cci::cci_param<int64_t> p_i64("p_i64", -9, broker_h, "", cci::CCI_ABSOLUTE_NAME, param_orig);
    cci::cci_param<long> p_long("p_long", 5, broker_h, "", cci::CCI_ABSOLUTE_NAME, param_orig);
    cci::cci_param<sc_dt::sc_int<16>> p_sc_int("p_sc_int", 7, broker_h, "", cci::CCI_ABSOLUTE_NAME, param_orig);
    cci::cci_param<sc_dt::sc_bigint<48>> p_sc_bigint("p_sc_bigint", -7, broker_h, "", cci::CCI_ABSOLUTE_NAME,
                                                     param_orig);
    cci::cci_param<sc_dt::sc_uint<16>> p_sc_uint("p_sc_uint", 7, broker_h, "", cci::CCI_ABSOLUTE_NAME, param_orig);
    cci::cci_param<unsigned> p_uint("p_uint", 5, broker_h, "", cci::CCI_ABSOLUTE_NAME, param_orig);
    cci::cci_param<uint64_t> p_u64("p_u64", 0x100000000ull, broker_h, "", cci::CCI_ABSOLUTE_NAME, param_orig);
    cci::cci_param<uint64_t> p_u64_max("p_u64_max", 0xffffffffffffffffull, broker_h, "", cci::CCI_ABSOLUTE_NAME,
                                       param_orig);

    gs::LuaFile_Tool lua;
    if (lua.config(broker_h, LUA_NUMBERS_FILE) < 0) {
        std::cerr << "Failed to read " << LUA_NUMBERS_FILE << std::endl;
        return 1;
    }

    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
