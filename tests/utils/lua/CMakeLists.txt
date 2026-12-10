add_executable(lua_test lua_test.cc)
target_link_libraries(lua_test qbox-common gtest gmock)
add_test(NAME lua_test COMMAND lua_test --gs_luafile ${CMAKE_CURRENT_SOURCE_DIR}/../test.lua --param top.cmdvalue=1010 --p top.allvalue=1050)
set_tests_properties(lua_test PROPERTIES TIMEOUT 30)

# Numbers read from a Lua file by LuaFile_Tool, in particular integers above 2^53.
add_executable(lua_numbers_test lua_numbers_test.cc)
target_link_libraries(lua_numbers_test qbox-common gtest gmock)
target_compile_definitions(lua_numbers_test PRIVATE LUA_NUMBERS_FILE="${CMAKE_CURRENT_SOURCE_DIR}/numbers.lua")
add_test(NAME lua_numbers_test COMMAND lua_numbers_test)
set_tests_properties(lua_numbers_test PROPERTIES TIMEOUT 30)
