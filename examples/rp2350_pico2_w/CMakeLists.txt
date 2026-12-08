cmake_minimum_required(VERSION 3.20)
set(PICO_BOARD pico2_w CACHE STRING "Pico 2 W")
set(PICO_PLATFORM rp2350-arm-s CACHE STRING "RP2350 ARM Cortex-M33")
include(pico_sdk_import.cmake)
project(NaWServer_pico2_w VERSION 0.1.0 LANGUAGES C CXX ASM)
option(NAWSERVER_DEMO_RP_BOUNDED_WIFI_WAIT "Experimental bare-metal response-wait workaround" OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(FREERTOS_KERNEL_PATH "${CMAKE_CURRENT_SOURCE_DIR}/.deps/FreeRTOS-Kernel" CACHE PATH "Pinned kernel")
set(FREERTOS_CONFIG_FILE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src" CACHE PATH "Demo RTOS configuration")
include("${FREERTOS_KERNEL_PATH}/portable/ThirdParty/Community-Supported-Ports/GCC/RP2350_ARM_NTZ/FreeRTOS_Kernel_import.cmake")
pico_sdk_init()
get_filename_component(NAWSERVER_ROOT "../.." ABSOLUTE)

include("${NAWSERVER_ROOT}/cmake/NaWServer.cmake")
nawserver_add_library(nawserver_rp_demo_core PLATFORM pico MANAGED NO_SSE)
target_include_directories(nawserver_rp_demo_core PUBLIC src)
target_compile_definitions(nawserver_rp_demo_core PUBLIC
    NAWSERVER_LWIP_SOCKET_COUNT=12
    NAWSERVER_DEMO_SHARED_CLIENTS=1 NAWSERVER_DEMO_BOOTSTRAP_HTTP=3
    NAWSERVER_DEMO_HTTP_MAXIMUM_REQUESTS=10 PICO_MALLOC_PANIC=0
    PICO_FLASH_SAFE_EXECUTE_SUPPORT_FREERTOS_SMP=1 PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=3000)
target_compile_options(nawserver_rp_demo_core PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-Wall;-Wextra>)
target_link_libraries(nawserver_rp_demo_core PUBLIC
    pico_stdlib pico_rand pico_unique_id pico_cyw43_arch_lwip_sys_freertos
    FreeRTOS-Kernel-Heap4 pico_flash hardware_flash hardware_watchdog)

add_library(rp_demo_littlefs STATIC .deps/littlefs/lfs.c .deps/littlefs/lfs_util.c)
target_include_directories(rp_demo_littlefs PUBLIC .deps/littlefs)
target_compile_definitions(rp_demo_littlefs PRIVATE LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR)
add_executable(nawserver_pico2_w
    src/main.cpp src/storage.cpp src/web_demo.cpp src/rtos_hooks.cpp src/showcase_api.cpp src/flash_guard.cpp)
target_include_directories(nawserver_pico2_w PRIVATE src .private build/generated)
target_link_libraries(nawserver_pico2_w PRIVATE nawserver_rp_demo_core rp_demo_littlefs)
target_compile_options(nawserver_pico2_w PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-Wall;-Wextra>)
set(rp_demo_firmware_limit 0x200000)
set(rp_demo_littlefs_bytes 0x1c0000)
# Keep the entire linked firmware below the first storage partition, including
# the Wi-Fi firmware and seeded web assets. The Pico SDK linker script is reused.
target_link_options(nawserver_pico2_w PRIVATE
    "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/src/flash_limits.ld")
if(NAWSERVER_DEMO_RP_BOUNDED_WIFI_WAIT)
    target_sources(nawserver_pico2_w PRIVATE src/cyw43_wait.c)
    target_link_options(nawserver_pico2_w PRIVATE "-Wl,--wrap=cyw43_await_background_or_timeout_us")
endif()
pico_enable_stdio_usb(nawserver_pico2_w 1)
pico_enable_stdio_uart(nawserver_pico2_w 0)
pico_set_program_name(nawserver_pico2_w "NaWServer RP2350 FreeRTOS demo")
pico_set_program_version(nawserver_pico2_w "0.1.0")
find_program(NODE_EXECUTABLE node REQUIRED)

set(NAWSERVER_DEMO_RP_HDMI_LVGL_PATH "" CACHE PATH "Build the Pico DVI Sock demo in the NaBootloader application partition using this LVGL tree")
if(NAWSERVER_DEMO_RP_HDMI_LVGL_PATH)
    if(NOT EXISTS "${NAWSERVER_DEMO_RP_HDMI_LVGL_PATH}/lvgl.h")
        message(FATAL_ERROR "NAWSERVER_DEMO_RP_HDMI_LVGL_PATH must point to an LVGL source tree")
    endif()
    file(GLOB_RECURSE demo_lvgl_sources CONFIGURE_DEPENDS "${NAWSERVER_DEMO_RP_HDMI_LVGL_PATH}/src/*.c")
    add_library(rp_showcase_lvgl STATIC ${demo_lvgl_sources})
    target_sources(rp_showcase_lvgl PRIVATE src/video_i1_blend.c)
    target_include_directories(rp_showcase_lvgl PUBLIC "${NAWSERVER_DEMO_RP_HDMI_LVGL_PATH}" PRIVATE src)
    target_compile_definitions(rp_showcase_lvgl PRIVATE LV_USE_DRAW_SW_ASM=LV_DRAW_SW_ASM_CUSTOM
        "LV_DRAW_SW_ASM_CUSTOM_INCLUDE=\"video_i1_blend.h\"")
    target_compile_definitions(rp_showcase_lvgl PUBLIC LV_CONF_SKIP=1 LV_USE_OS=0 LV_FONT_MONTSERRAT_12=1 "LV_MEM_SIZE=(24U*1024U)")
    target_compile_options(rp_showcase_lvgl PRIVATE -Os)
    # A 125 MHz HSTX clock yields a uniform 25 MHz pixel clock with the 5-cycle TMDS shifter.
    target_compile_definitions(nawserver_rp_demo_core PUBLIC NAWSERVER_DEMO_RP_HDMI=1 SYS_CLK_KHZ=125000)


        get_filename_component(default_cbor_root "${NAWSERVER_DEMO_RP_HDMI_LVGL_PATH}/../../../.." ABSOLUTE)
    set(NAWSERVER_DEMO_RP_NACBORUI_PATH "${default_cbor_root}" CACHE PATH "NaCBORUIforLVGL source tree")
    set(na "${NAWSERVER_DEMO_RP_NACBORUI_PATH}")
    set(NAWSERVER_DEMO_RP_TINYCBOR_PATH "${NAWSERVER_DEMO_RP_HDMI_LVGL_PATH}/../espressif__cbor/tinycbor/src" CACHE PATH "TinyCBOR sources")
    set(cb "${NAWSERVER_DEMO_RP_TINYCBOR_PATH}")
    if(NOT EXISTS "${na}/include/lvgl_cbor/screen_runtime.hpp" OR NOT EXISTS "${cb}/cbor.h")
        message(FATAL_ERROR "Set NAWSERVER_DEMO_RP_NACBORUI_PATH and NAWSERVER_DEMO_RP_TINYCBOR_PATH for the HDMI scenes")
    endif()
    add_library(rp_showcase_cbor STATIC
        "${cb}/cborparser.c" "${cb}/cborparser_float.c"
        "${cb}/cborvalidation.c" "${cb}/cborerrorstrings.c")
    target_include_directories(rp_showcase_cbor PUBLIC "${cb}")
    add_library(rp_showcase_screens STATIC)
    foreach(name capabilities style_service style_runtime style_dispatch screen_runtime
            screen_decode widget_registry widget_dispatch screen_styles data_value
            data_registry data_catalog binding_expression screen_bindings screen_views)
        target_sources(rp_showcase_screens PRIVATE "${na}/src/${name}.cpp")
    endforeach()
    target_include_directories(rp_showcase_screens PUBLIC "${na}/include")
    target_compile_definitions(rp_showcase_screens PUBLIC LVGL_CBOR_NUMBER_FORMAT=2
        LVGL_CBOR_HAS_DATA_BINDINGS=0 LVGL_CBOR_HAS_COMPOSITION=0 LVGL_CBOR_HAS_PROJECT_SERVICE=0)
    target_compile_options(rp_showcase_screens PRIVATE -Os)
    target_link_libraries(rp_showcase_screens PUBLIC rp_showcase_lvgl rp_showcase_cbor)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/video_packets.hpp"
        COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack-video-scenes.mjs"
            "${na}" "${CMAKE_CURRENT_BINARY_DIR}/video_packets.hpp"
        DEPENDS tools/pack-video-scenes.mjs scenes/flight.json scenes/system.json scenes/colors.json
            scenes/animation.json scenes/color_range.json scenes/cube.json scenes/mountains.json scenes/neon.json scenes/mountains_gneon.json scenes/magic-spiral.rgb565
        VERBATIM)
    target_include_directories(nawserver_pico2_w PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${na}/examples/s3_style_lab/main")
    # Optimize the clock shader and heat simulation for speed inside the HDMI demo only.
    set_source_files_properties(src/video_neon.cpp src/video_terrain_gneon.cpp PROPERTIES COMPILE_OPTIONS -O3)
    target_sources(nawserver_pico2_w PRIVATE src/video.cpp src/video_api.cpp src/video_clock.cpp src/video_scenes.cpp src/video_cube.cpp src/video_terrain.cpp src/video_terrain_gneon.cpp src/video_neon.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/video_packets.hpp")
    target_link_libraries(nawserver_pico2_w PRIVATE rp_showcase_screens hardware_dma pico_lwip_sntp)
    set(NAWSERVER_DEMO_NABOOTLOADER_PATH "" CACHE PATH "NaBootloader checkout")
    set(NABOOTLOADER_NAWFSTORE_PATH "" CACHE PATH "NaWFstore checkout")
    set(NABOOTLOADER_KEY_DIR "" CACHE PATH "Optional directory containing private bootloader_key.h")
    if(NOT EXISTS "${NAWSERVER_DEMO_NABOOTLOADER_PATH}/boards/pico2_w/layout.cmake" OR
       NOT EXISTS "${NABOOTLOADER_NAWFSTORE_PATH}/include/NaWFstore/detail/Nwf1.hpp")
        message(FATAL_ERROR "HDMI needs NaBootloader and NaWFstore")
    endif()
    include("${NAWSERVER_DEMO_NABOOTLOADER_PATH}/boards/pico2_w/layout.cmake")
    set(NABOOTLOADER_PICO_LAYOUT_HEADERS "${CMAKE_CURRENT_BINARY_DIR}")
    set(NABOOTLOADER_NVS ON)
    add_subdirectory("${NAWSERVER_DEMO_NABOOTLOADER_PATH}" nabootloader)
    add_subdirectory("${NAWSERVER_DEMO_NABOOTLOADER_PATH}/platform/rp2350" nabootloader_rp2350)
    add_subdirectory("${NAWSERVER_DEMO_NABOOTLOADER_PATH}/modules/pico_wifi" nabootloader_wifi)
    include("${NAWSERVER_DEMO_NABOOTLOADER_PATH}/modules/web/access.cmake")
    nabootloader_add_pico_access(nabootloader_pico_access)
    target_link_libraries(nabootloader_pico_wifi PUBLIC nawserver_rp_demo_core)
    target_link_libraries(nawserver_pico2_w PRIVATE nabootloader_pico_wifi nabootloader_pico_access)
    set(rp_demo_firmware_limit ${NB_APP_SIZE})
    set(rp_demo_littlefs_bytes ${NB_FS_SIZE})
    pico_hash_binary(nawserver_pico2_w)
endif()
target_link_options(nawserver_pico2_w BEFORE PRIVATE "-Wl,--defsym=rp_demo_firmware_limit=${rp_demo_firmware_limit}")
pico_add_extra_outputs(nawserver_pico2_w)
add_custom_command(TARGET nawserver_pico2_w POST_BUILD
    COMMAND ${NODE_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-layout.mjs"
        "$<TARGET_FILE:nawserver_pico2_w>.bin" ${rp_demo_firmware_limit} ${rp_demo_littlefs_bytes} VERBATIM)
if(NAWSERVER_DEMO_RP_HDMI_LVGL_PATH)
    add_custom_command(TARGET nawserver_pico2_w POST_BUILD
        COMMAND picotool uf2 convert "$<TARGET_FILE:nawserver_pico2_w>"
            "${CMAKE_CURRENT_BINARY_DIR}/nawserver_pico2_w.slot.uf2" --family rp2350-arm-s
        VERBATIM)
endif()
