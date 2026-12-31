gs_create_dymod(qemu_cpu_hexagon)

target_include_directories(
    qemu_cpu_hexagon PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/hexagon_globalreg/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/irq-ctrl/hexagon_l2vic/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/hexagon_tlb/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/hexagon_hmx_context/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/hexagon_hvx_context/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/qemu-components/hexagon_hvx_contexts/include>
)

target_link_libraries(qemu_cpu_hexagon PRIVATE hexagon_globalreg hexagon_tlb hexagon_hmx_context hexagon_hvx_context
                      hexagon_hvx_contexts)
