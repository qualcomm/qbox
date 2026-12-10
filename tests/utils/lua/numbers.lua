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

-- small values, and the limits of the signed range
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

-- hexadecimal literals wrap around modulo 2^64 in Lua, so this is the integer -1
wrapped = 0xffffffffffffffff
