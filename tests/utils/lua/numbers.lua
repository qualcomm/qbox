-- Values read by lua_numbers_test.cc.
--
-- Lua 5.4 integers are 64 bit. The ones above 2^53 cannot be represented by a double, so they must
-- reach the CCI configuration without going through one.

-- 0x1122334455667788 as a double is 0x1122334455667800
big_hex = 0x1122334455667788
big_dec = 1234605616436508552 -- the same value, in decimal

-- 2^53 + 1 is the first integer a double cannot represent (it would become 2^53)
first_inexact = 9007199254740993

-- 2^63 - 1 as a double is 2^63
max_i64 = 0x7fffffffffffffff

-- Small values, and the limits of the signed range. Every Lua integer in the file is stored as its
-- unsigned bit pattern, so the negative ones are uint64 values with bit 63 set (-42 is
-- 0xffffffffffffffd6, and only a uint64_t parameter can read it). i64() below marks a signed one.
small = 42
negative = -42
min_i64 = -0x7fffffffffffffff - 1
big_negative = -0x1122334455667788

-- nested tables are flattened to `<table>.<key>`
blk = { regs = { reset = 0x1122334455667788; }; }

-- Lua floats are doubles, even when the value is whole (`^`, exponents, decimal points and `/`
-- always give a float)
float_integral = 2^32
float_exp = 1e3
float_point = 4.0
fraction = 1.5

div_float = 8 / 2           -- the float 4.0
div_fraction = 7 / 2        -- the float 3.5
idiv = 8 // 2               -- the integer 4
idiv_floor = 7 // 2         -- the integer 3, rounded down
idiv_negative = -7 // 2     -- the integer -4, rounded down (not towards zero)
idiv_float = 7.0 // 2       -- the float 3.0 (a float operand gives a float)

-- Above 2^53 only `//` is exact: `/` converts to a double first, which rounds.
idiv_big = 0x1122334455667788 // 2
div_big = 0x1122334455667788 / 2

-- hexadecimal literals wrap around modulo 2^64 in Lua, so this is the integer -1: the bit pattern
-- 0xffffffffffffffff, which is what a uint64_t parameter wants
wrapped = 0xffffffffffffffff

-- i64() marks a signed integer, which is stored as an int64: a negative value is only readable by a
-- signed parameter then (a plain -1 above is the uint64 0xffffffffffffffff).
i64_negative = i64(-42)
i64_min = i64(-0x7fffffffffffffff - 1)
i64_small = i64(42)                      -- fits an unsigned integer too
i64_string = i64("-0x10")
i64_blk = { regs = { offset = i64(-8); }; }
i64_list = { i64(-1), 1 }

-- Arithmetic on an i64 is Lua's own on the integer inside, and gives an i64 (a float stays a float).
i64_add = i64(-5) + 3                    -- -2
i64_add_lhs = 3 + i64(-5)
i64_sub_wrap = i64(-0x7fffffffffffffff - 1) - 1 -- wraps modulo 2^64: INT64_MAX
i64_mul = i64(-6) * 7
i64_idiv = i64(-7) // 2                  -- -4, rounded down
i64_mod = i64(-7) % 3                    -- 2, the sign of the divisor
i64_and = i64(-1) & 0xff00
i64_or = i64(-0x8000000000000000) | 1
i64_xor = i64(-1) ~ 0xff
i64_shl = i64(1) << 63
i64_shr = i64(-1) >> 63                  -- logical: 1
i64_neg = -i64(5)
i64_bnot = ~i64(0)                       -- -1
i64_div = i64(-7) / 2                    -- the float -3.5
i64_pow = i64(2) ^ 3                     -- the float 8.0
i64_add_float = i64(1) + 0.5             -- the float 1.5

-- comparison is signed
i64_lt = i64(-1) < 0
i64_le = i64(-1) <= i64(-1)
i64_gt = i64(5) > -3
i64_eq = i64(-1) == i64(-1)
i64_ne = i64(-1) ~= i64(1)
-- Lua doesn't ask an i64 when it is compared with a plain integer (different types): never equal
i64_eq_integer = i64(-1) == -1

-- GET() of an unsigned value above 2^63 - 1 is the same bit pattern as a Lua integer (it is negative
-- there), which is stored back as the same uint64. The value of a signed parameter is an i64, so that
-- it is written back as a signed integer, and so is a negative preset (a preset has no type: a value
-- that is not negative could be either). The test sets get_in_big, get_in_small, get_in_neg,
-- get_in_neg_int and get_in_pos_*, and creates the parameters p_*, before reading this file.
get_big = GET("get_in_big")
get_big_type = math.type(GET("get_in_big"))
get_big_value = GET("get_in_big") == -1   -- true: the integer -1 is the bit pattern
get_small = GET("get_in_small")
get_small_type = math.type(GET("get_in_small"))
get_neg = GET("get_in_neg")
get_neg_type = type(GET("get_in_neg"))
get_neg_add = GET("get_in_neg") + 1
-- the same for a negative value that was set as an int
get_neg_int = GET("get_in_neg_int")

-- A preset that is not negative and was set as a signed type (int64_t, int) is both a signed and an
-- unsigned integer in CCI. With no parameter to tell its type it is a plain integer, not an i64 and
-- not an unsupported type (which would abort). The test sets get_in_pos_i64 and get_in_pos_int.
get_pos_i64 = GET("get_in_pos_i64")
get_pos_i64_type = math.type(GET("get_in_pos_i64")) or type(GET("get_in_pos_i64"))
get_pos_int = GET("get_in_pos_int")
get_pos_int_type = math.type(GET("get_in_pos_int")) or type(GET("get_in_pos_int"))
get_pos_i64_max = GET("get_in_pos_i64_max")
get_pos_i64_max_type = math.type(GET("get_in_pos_i64_max")) or type(GET("get_in_pos_i64_max"))

-- the value of a signed parameter is an i64 even if it is not negative, an unsigned one is a plain
-- integer (the bit pattern for a value above 2^63 - 1)
p_int = GET("p_int")                  -- int, 7
p_int_type = type(GET("p_int"))
p_i64 = GET("p_i64")                  -- int64_t, -9
p_i64_type = type(GET("p_i64"))
p_i64_add = GET("p_i64") + 1
p_long_type = type(GET("p_long"))     -- long, 5
-- sc_int<N> and sc_bigint<N> are not recognized as signed types, only the sign of the value tells
p_sc_int_type = math.type(GET("p_sc_int"))    -- sc_int<16>, 7: a plain integer
p_sc_bigint_type = type(GET("p_sc_bigint"))   -- sc_bigint<48>, -7: an i64, as it is negative
p_sc_uint_type = math.type(GET("p_sc_uint"))  -- sc_uint<16>, 7
p_uint = GET("p_uint")                -- unsigned, 5
p_uint_type = math.type(GET("p_uint"))
p_u64 = GET("p_u64")                  -- uint64_t, 0x100000000
p_u64_type = math.type(GET("p_u64"))
p_u64_max = GET("p_u64_max")          -- uint64_t, UINT64_MAX
p_u64_max_type = math.type(GET("p_u64_max"))
