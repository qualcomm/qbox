gs_create_dymod(hexagon_hvx_contexts)

target_include_directories(
    hexagon_hvx_contexts PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/hexagon_hmx_context/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/hexagon_hvx_context/include>
)
