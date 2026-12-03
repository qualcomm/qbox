Storage = {
    lua_platform = {
        gen_top = {
            moduletype = "PlatformTop",
            args = { "&storage" },
            reg_router = { target_socket = { address = 0, size = 0x1000 } },
        },
        reset = {
            moduletype = "ResetSource",
            reset = { bind = "&storage.reset" },
        },
        storage = {
            moduletype = "register_reset_loader",
            zipfile = os.getenv("REGISTER_RESET_TEST_PLATFORM"),
            target_socket = { address = 0, size = 0x1000 },
        },
        flat = {
            moduletype = "register_reset_loader",
            zipfile = os.getenv("REGISTER_RESET_TEST_FLAT"),
            target_socket = { address = 0, size = 0x1000 },
        },
    },
}
