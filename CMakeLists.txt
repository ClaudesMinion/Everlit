cmake_minimum_required(VERSION 3.24)
project(linux_amdnr_rdna3 LANGUAGES CXX)
file(STRINGS tools/release/VERSION EVERLIT_VERSION LIMIT_COUNT 1)   # shown in the app, the menu and the log
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS tools/release/VERSION)
add_compile_definitions(EVERLIT_VERSION="${EVERLIT_VERSION}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(UPSTREAM ${CMAKE_SOURCE_DIR}/upstream)
if(NOT EXISTS ${UPSTREAM}/linux/src/core/nr_runtime.cpp)
  message(FATAL_ERROR "upstream/ is missing: clone DLSSNR-RDNA3 at v0.1.1-z1e.5 there (tools/setup.sh does it)")
endif()

# The host must be compiled with exactly the defines the shaders were built with
# (upstream/linux/build/arch/rdna3.sh); the runtime refuses a shader folder that disagrees.
execute_process(
  COMMAND bash -c "source linux/build/arch/rdna3.sh; printf '%s;' \"\${NR_PRODUCT_DEFINES[@]}\""
  WORKING_DIRECTORY ${UPSTREAM}
  OUTPUT_VARIABLE NR_RDNA3_DEFINES
  RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "cannot read upstream/linux/build/arch/rdna3.sh")
endif()
string(REGEX REPLACE ";$" "" NR_RDNA3_DEFINES "${NR_RDNA3_DEFINES}")
message(STATUS "rdna3 host defines: ${NR_RDNA3_DEFINES}")

find_package(Vulkan REQUIRED)
find_package(Threads REQUIRED)

# A wait inside the network's shaders gives up after this many polls. Upstream's 4194304 lasts 0.41 s on the 8060S (98 ns a
# poll) and the one-workgroup-per-window runs spend it many times over, while amdgpu resets the GPU after 2 s. 131072 is 13 ms.
set(AMDNR_WAIT_POLLS 131072)
set(CORE ${CMAKE_BINARY_DIR}/gen/core)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${UPSTREAM}/linux/src/core/nr_graph.cpp)
file(READ ${UPSTREAM}/linux/src/core/nr_graph.cpp graph)
string(REPLACE "\"--persist-spin\", \"4194304\"" "\"--persist-spin\", \"${AMDNR_WAIT_POLLS}\"" bounded "${graph}")
if(bounded STREQUAL graph)
  message(FATAL_ERROR "nr_graph.cpp: the poll limit is not where it was")
endif()
file(WRITE ${CORE}/nr_graph.cpp "${bounded}")
# Runtime gains the network in two parts for a plain frame (upstream offers it with a game's motion vectors only)
file(GLOB CORE_HEADERS ${UPSTREAM}/linux/src/core/*.hpp ${UPSTREAM}/linux/src/core/*.h)
foreach(f ${CORE_HEADERS})
  get_filename_component(n ${f} NAME)
  configure_file(${f} ${CORE}/${n} COPYONLY)
endforeach()
file(READ ${UPSTREAM}/linux/src/core/nr_runtime.hpp text)
set(at "    RecordResult record(VkCommandBuffer, const ColourFrame&, const Controls&, bool reset);\n")
string(REPLACE "${at}" "${at}    // linux-amdnr: record in parts (NetworkSplit), and the steps it can be cut before\n    RecordResult record_split(VkCommandBuffer, const ColourFrame&, const Controls&, NetworkSplit&);\n    std::vector<uint32_t> split_points() const;\n" more "${text}")
if(more STREQUAL text)
  message(FATAL_ERROR "nr_runtime.hpp: Runtime::record is not where it was")
endif()
file(WRITE ${CORE}/nr_runtime.hpp "${more}")
file(READ ${UPSTREAM}/linux/src/core/nr_runtime.cpp text)
file(READ ${CMAKE_SOURCE_DIR}/src/core/runtime_split.inc split)
set(at "ControlMaskResult Runtime::record_all(")
string(REPLACE "${at}" "${split}\n${at}" more "${text}")
if(more STREQUAL text)
  message(FATAL_ERROR "nr_runtime.cpp: Runtime::record_all is not where it was")
endif()
# The check of the waits is on unless NR_GAME_CHECK=0. Here and not with setenv(), which would run inside the game, where another
# thread may be in getenv().
string(REPLACE "if (!e || std::atoi(e) != 1) { k.off = true; return; }" "if (e && std::atoi(e) != 1) { k.off = true; return; }" text "${more}")
if(text STREQUAL more)
  message(FATAL_ERROR "nr_runtime.cpp: NR_GAME_CHECK is not read where it was")
endif()
# amdnr_vk.cpp stops the network when it sees this text in the log (kWaitFailed there): both places that report a failed wait
string(REGEX MATCHALL "waits ran out by" found "${text}")
list(LENGTH found found)
if(NOT found EQUAL 2)
  message(FATAL_ERROR "nr_runtime.cpp: a failed wait is not reported as it was (${found} places): the stall guard would miss it")
endif()
file(WRITE ${CORE}/nr_runtime.cpp "${text}")   # includes the nr_graph.cpp beside it
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/core/runtime_split.inc)

# Upstream's native engine: no PE code, only the Vulkan runtime and its native planner.
add_library(nr_upstream_core STATIC
  ${CORE}/nr_runtime.cpp
  ${UPSTREAM}/linux/src/core/nr_wilsjo2.cpp
  ${UPSTREAM}/linux/src/core/nr_native_plan.cpp)
target_include_directories(nr_upstream_core PUBLIC
  ${UPSTREAM}/toolchain/Vulkan-Headers/include
  ${UPSTREAM}/linux/src/core)
target_compile_options(nr_upstream_core PUBLIC ${NR_RDNA3_DEFINES})
target_compile_options(nr_upstream_core PRIVATE -w)
target_link_libraries(nr_upstream_core PUBLIC Vulkan::Vulkan Threads::Threads)

# Benchmark: GPU cost of the upstream runtime on one repeated frame (Runtime::last_gpu_ms).
add_executable(nr_bench tests/nr_bench.cpp)
target_include_directories(nr_bench PRIVATE ${UPSTREAM}/linux/test)
target_link_libraries(nr_bench PRIVATE nr_upstream_core)

# The same core with the int4 layers (CC_SMALL_FP8_OPTIMIZED Ultra, SILVER_OPTIMIZED Balanced+): needs
# VK_KHR_pipeline_binary on the device, which nrvk enables in this build.
add_library(nr_upstream_core_int4 STATIC
  ${CORE}/nr_runtime.cpp
  ${UPSTREAM}/linux/src/core/nr_wilsjo2.cpp
  ${UPSTREAM}/linux/src/core/nr_native_plan.cpp)
target_include_directories(nr_upstream_core_int4 PUBLIC
  ${UPSTREAM}/toolchain/Vulkan-Headers/include
  ${UPSTREAM}/linux/src/core)
target_compile_options(nr_upstream_core_int4 PUBLIC ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_compile_options(nr_upstream_core_int4 PRIVATE -w)
target_link_libraries(nr_upstream_core_int4 PUBLIC Vulkan::Vulkan Threads::Threads)

add_executable(nr_bench_int4 tests/nr_bench.cpp)
target_include_directories(nr_bench_int4 PRIVATE ${UPSTREAM}/linux/test)
target_link_libraries(nr_bench_int4 PRIVATE nr_upstream_core_int4)

# ---- libamdnr_vk.so: the C ABI (include/amdnr_vk.h) over the int4 core -------------------------------------------
find_program(GLSLANG glslangValidator REQUIRED)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/gen)
set(AMDNR_HDR_SPV)
foreach(pass 0 1 2 3 4 5)
  set(out ${CMAKE_BINARY_DIR}/gen/amdnr_hdr${pass}_spv.h)
  add_custom_command(OUTPUT ${out}
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=${pass} -I${UPSTREAM}/linux/shaders/wilsjo2 -I${UPSTREAM}/linux/shaders/rdna4/include --vn amdnr_hdr${pass}_spv -o ${out}
            ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_hdr.comp
    DEPENDS src/shaders/amdnr_hdr.comp ${UPSTREAM}/linux/shaders/wilsjo2/wilsjo2_common.glsl)
  list(APPEND AMDNR_HDR_SPV ${out})
endforeach()
set(AMDNR_STEADY_SPV ${CMAKE_BINARY_DIR}/gen/amdnr_steady_spv.h)
add_custom_command(OUTPUT ${AMDNR_STEADY_SPV}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn amdnr_steady_spv -o ${AMDNR_STEADY_SPV} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_steady.comp
  DEPENDS src/shaders/amdnr_steady.comp)
set(AMDNR_REUSE_SPV ${CMAKE_BINARY_DIR}/gen/amdnr_reuse_spv.h)
add_custom_command(OUTPUT ${AMDNR_REUSE_SPV}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn amdnr_reuse_spv -o ${AMDNR_REUSE_SPV} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_reuse.comp
  DEPENDS src/shaders/amdnr_reuse.comp)
set(AMDNR_GUIDE_SPV ${CMAKE_BINARY_DIR}/gen/amdnr_reuse_guide_spv.h)
add_custom_command(OUTPUT ${AMDNR_GUIDE_SPV}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DGUIDE=1 --vn amdnr_reuse_guide_spv -o ${AMDNR_GUIDE_SPV} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_reuse.comp
  DEPENDS src/shaders/amdnr_reuse.comp)
set(out ${CMAKE_BINARY_DIR}/gen/amdnr_guide_spv.h)
add_custom_command(OUTPUT ${out}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn amdnr_guide_spv -o ${out} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_guide.comp
  DEPENDS src/shaders/amdnr_guide.comp)
list(APPEND AMDNR_GUIDE_SPV ${out})
set(AMDNR_FOVEA_SPV)
foreach(pass 0 1 2)
  set(out ${CMAKE_BINARY_DIR}/gen/amdnr_fovea${pass}_spv.h)
  add_custom_command(OUTPUT ${out}
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=${pass} --vn amdnr_fovea${pass}_spv -o ${out} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_fovea.comp
    DEPENDS src/shaders/amdnr_fovea.comp)
  list(APPEND AMDNR_FOVEA_SPV ${out})
endforeach()
set(AMDNR_KEEP_SPV ${CMAKE_BINARY_DIR}/gen/amdnr_keep_spv.h)
add_custom_command(OUTPUT ${AMDNR_KEEP_SPV}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn amdnr_keep_spv -o ${AMDNR_KEEP_SPV} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_keep.comp
  DEPENDS src/shaders/amdnr_keep.comp)
set(AMDNR_HUD_SPV)
foreach(pass 0 1 2)
  set(out ${CMAKE_BINARY_DIR}/gen/amdnr_hud${pass}_spv.h)
  add_custom_command(OUTPUT ${out}
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=${pass} --vn amdnr_hud${pass}_spv -o ${out} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_hud.comp
    DEPENDS src/shaders/amdnr_hud.comp)
  list(APPEND AMDNR_HUD_SPV ${out})
endforeach()
set(out ${CMAKE_BINARY_DIR}/gen/amdnr_hud_guide_spv.h)
add_custom_command(OUTPUT ${out}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=0 -DGUIDE=1 --vn amdnr_hud_guide_spv -o ${out} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_hud.comp
  DEPENDS src/shaders/amdnr_hud.comp)
list(APPEND AMDNR_HUD_SPV ${out})
set(out ${CMAKE_BINARY_DIR}/gen/amdnr_hud_marks_spv.h)
add_custom_command(OUTPUT ${out}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=1 -DMARKS=1 --vn amdnr_hud_marks_spv -o ${out} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_hud.comp
  DEPENDS src/shaders/amdnr_hud.comp)
list(APPEND AMDNR_HUD_SPV ${out})
set(out ${CMAKE_BINARY_DIR}/gen/amdnr_hud_mark_tiles_spv.h)
add_custom_command(OUTPUT ${out}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=3 -DMARKS=1 --vn amdnr_hud_mark_tiles_spv -o ${out} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_hud.comp
  DEPENDS src/shaders/amdnr_hud.comp)
list(APPEND AMDNR_HUD_SPV ${out})
foreach(pass 0 1 2 3 4)
  set(out ${CMAKE_BINARY_DIR}/gen/amdnr_text${pass}_spv.h)
  add_custom_command(OUTPUT ${out}
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=${pass} --vn amdnr_text${pass}_spv -o ${out} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_text.comp
    DEPENDS src/shaders/amdnr_text.comp)
  list(APPEND AMDNR_HUD_SPV ${out})
endforeach()
set(AMDNR_SHARPEN_SPV ${CMAKE_BINARY_DIR}/gen/amdnr_sharpen_spv.h)
add_custom_command(OUTPUT ${AMDNR_SHARPEN_SPV}
  COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn amdnr_sharpen_spv -o ${AMDNR_SHARPEN_SPV} ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_sharpen.comp
  DEPENDS src/shaders/amdnr_sharpen.comp)
add_library(amdnr_vk_code OBJECT src/core/amdnr_vk.cpp src/core/extent.cpp ${AMDNR_SHARPEN_SPV} ${AMDNR_HUD_SPV} ${AMDNR_KEEP_SPV} ${AMDNR_HDR_SPV} ${AMDNR_STEADY_SPV} ${AMDNR_REUSE_SPV} ${AMDNR_GUIDE_SPV} ${AMDNR_FOVEA_SPV})
target_include_directories(amdnr_vk_code BEFORE PRIVATE ${CORE} ${CMAKE_BINARY_DIR}/gen ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(amdnr_vk_code PRIVATE nr_upstream_core_int4)
set_target_properties(amdnr_vk_code PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
add_library(amdnr_vk SHARED $<TARGET_OBJECTS:amdnr_vk_code>)
target_include_directories(amdnr_vk PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(amdnr_vk PRIVATE nr_upstream_core_int4)
set_target_properties(amdnr_vk PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
                      VERSION 0.1.0 SOVERSION 0)
# only amdnr_* leaves the library: upstream's symbols stay inside
target_link_options(amdnr_vk PRIVATE -Wl,--exclude-libs,ALL -Wl,--no-undefined)
# physical-device queries go through amdnr_vk.cpp's __wrap_*: right inside a layer too
foreach(f vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties2 vkGetPhysicalDeviceFeatures2 vkGetPhysicalDeviceMemoryProperties
          vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceFormatProperties vkGetPhysicalDeviceFormatProperties2
          vkEnumerateDeviceExtensionProperties)
  target_link_options(amdnr_vk PRIVATE -Wl,--wrap=${f})
  list(APPEND AMDNR_WRAPS -Wl,--wrap=${f})
endforeach()

# ---- VK_LAYER_EVERLIT_neural: the library at vkQueuePresentKHR, with the menu ---------------------------------------
set(IMGUI ${CMAKE_SOURCE_DIR}/third_party/imgui)
if(NOT EXISTS ${IMGUI}/imgui.cpp)
  message(FATAL_ERROR "third_party/imgui is missing: git clone --depth 1 --branch v1.93.1 https://github.com/ocornut/imgui third_party/imgui")
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
pkg_get_variable(WAYLAND_PROTOCOLS wayland-protocols pkgdatadir)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
set(GEN ${CMAKE_BINARY_DIR}/gen)
set(RELPTR ${WAYLAND_PROTOCOLS}/unstable/relative-pointer/relative-pointer-unstable-v1.xml)
add_custom_command(OUTPUT ${GEN}/relative-pointer-client.h ${GEN}/relative-pointer.c
  COMMAND ${WAYLAND_SCANNER} client-header ${RELPTR} ${GEN}/relative-pointer-client.h
  COMMAND ${WAYLAND_SCANNER} private-code ${RELPTR} ${GEN}/relative-pointer.c DEPENDS ${RELPTR})
set(COLOURS ${WAYLAND_PROTOCOLS}/staging/color-management/color-management-v1.xml)
add_custom_command(OUTPUT ${GEN}/color-management-client.h ${GEN}/color-management.c
  COMMAND ${WAYLAND_SCANNER} client-header ${COLOURS} ${GEN}/color-management-client.h
  COMMAND ${WAYLAND_SCANNER} private-code ${COLOURS} ${GEN}/color-management.c DEPENDS ${COLOURS})
add_executable(embed_font ${IMGUI}/misc/fonts/binary_to_compressed_c.cpp)
add_custom_command(OUTPUT ${GEN}/roboto_font.h
  COMMAND embed_font ${IMGUI}/misc/fonts/Roboto-Medium.ttf roboto_font > ${GEN}/roboto_font.h DEPENDS embed_font)
set(UI_SPV)
foreach(n 0 1 2 3)
  add_custom_command(OUTPUT ${GEN}/ui_frag_${n}.h
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DSPACE=${n} --vn ui_frag_${n} -o ${GEN}/ui_frag_${n}.h ${CMAKE_SOURCE_DIR}/src/shaders/ui.frag
    DEPENDS src/shaders/ui.frag)
  list(APPEND UI_SPV ${GEN}/ui_frag_${n}.h)
endforeach()
foreach(stage vert frag)   # Auto HDR
  add_custom_command(OUTPUT ${GEN}/amdnr_expand_${stage}_spv.h
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 --vn amdnr_expand_${stage}_spv -o ${GEN}/amdnr_expand_${stage}_spv.h ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_expand.${stage}
    DEPENDS src/shaders/amdnr_expand.${stage})
  list(APPEND EXPAND_SPV ${GEN}/amdnr_expand_${stage}_spv.h)
endforeach()
foreach(pass 0 1 2)   # the game data probe
  add_custom_command(OUTPUT ${GEN}/amdnr_probe${pass}_spv.h
    COMMAND ${GLSLANG} -V --target-env vulkan1.3 -DPASS=${pass} --vn amdnr_probe${pass}_spv -o ${GEN}/amdnr_probe${pass}_spv.h ${CMAKE_SOURCE_DIR}/src/shaders/amdnr_probe.comp
    DEPENDS src/shaders/amdnr_probe.comp)
  list(APPEND PROBE_SPV ${GEN}/amdnr_probe${pass}_spv.h)
endforeach()
enable_language(C)
# One file, the library inside it: Proton's container imports a layer without looking beside it for more
add_library(amdnr_layer SHARED $<TARGET_OBJECTS:amdnr_vk_code> src/layer/layer.cpp src/layer/menu.cpp src/layer/input.cpp src/layer/pads.cpp src/layer/probe.cpp ${PROBE_SPV} ${GEN}/relative-pointer.c ${GEN}/relative-pointer-client.h ${GEN}/color-management.c ${GEN}/color-management-client.h
  ${GEN}/roboto_font.h ${UI_SPV} ${EXPAND_SPV} ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
  ${IMGUI}/backends/imgui_impl_vulkan.cpp)
target_include_directories(amdnr_layer PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${GEN} ${IMGUI} ${IMGUI}/backends)
target_compile_definitions(amdnr_layer PRIVATE VK_USE_PLATFORM_WAYLAND_KHR VK_USE_PLATFORM_XCB_KHR IMGUI_IMPL_VULKAN_NO_PROTOTYPES IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEMO_WINDOWS)
target_include_directories(amdnr_layer PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(amdnr_layer PRIVATE nr_upstream_core_int4 PkgConfig::XCB PkgConfig::WAYLAND Threads::Threads ${CMAKE_DL_LIBS})
set_target_properties(amdnr_layer PROPERTIES OUTPUT_NAME VkLayer_everlit CXX_VISIBILITY_PRESET hidden C_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
                      BUILD_RPATH_USE_ORIGIN ON INSTALL_RPATH "$ORIGIN")
# -Bsymbolic: a game with its own ImGui keeps to its own, and so do we
target_link_options(amdnr_layer PRIVATE ${AMDNR_WRAPS} -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,-Bsymbolic)
set(AMDNR_LAYER_LIBRARY ${CMAKE_BINARY_DIR}/libVkLayer_everlit.so)
configure_file(src/layer/everlit_layer.json.in ${CMAKE_BINARY_DIR}/layer/everlit_layer.json @ONLY)

# ---- the desktop app: only where Qt 6 is ---------------------------------------------------------------------------
# What it shares with the layer beyond headers: the keys' names, and what the desktop says of its displays
add_library(everlit_input STATIC src/layer/input.cpp src/layer/pads.cpp ${GEN}/relative-pointer.c ${GEN}/relative-pointer-client.h ${GEN}/color-management.c ${GEN}/color-management-client.h)
target_include_directories(everlit_input PRIVATE ${GEN} PUBLIC ${UPSTREAM}/toolchain/Vulkan-Headers/include)
target_compile_definitions(everlit_input PRIVATE VK_USE_PLATFORM_WAYLAND_KHR VK_USE_PLATFORM_XCB_KHR)
target_link_libraries(everlit_input PUBLIC PkgConfig::XCB PkgConfig::WAYLAND Threads::Threads)
find_package(Qt6 QUIET COMPONENTS Widgets Svg)
if(Qt6_FOUND)
  add_executable(everlit src/app/main.cpp src/core/extent.cpp)
  target_include_directories(everlit PRIVATE ${CORE} ${CMAKE_SOURCE_DIR}/include)
  target_link_libraries(everlit PRIVATE everlit_input nr_upstream_core_int4 Qt6::Widgets)
  # what it asks of the graphics card, in a process of its own (src/app/gpu.cpp)
  add_executable(everlit-gpu src/app/gpu.cpp)
  target_include_directories(everlit-gpu PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
  target_compile_options(everlit-gpu PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
  target_link_libraries(everlit-gpu PRIVATE amdnr_vk everlit_input Vulkan::Vulkan)
else()
  message(STATUS "Qt 6 not found: without the desktop app")
endif()

# layer_test: a window (GLFW) showing a picture through a real swapchain
find_package(glfw3 REQUIRED)
add_executable(layer_test tests/layer_test.cpp)
target_link_libraries(layer_test PRIVATE glfw Vulkan::Vulkan)
# probe_test: a window whose depth and motion are known, for the game data probe (tests/probe_check.py judges)
add_executable(probe_test tests/probe_test.cpp)
target_link_libraries(probe_test PRIVATE glfw Vulkan::Vulkan Threads::Threads)

# ---- tests --------------------------------------------------------------------------------------------------------
add_executable(headless_test tests/headless_test.cpp)
# nrvk.hpp (upstream's test device) with the int4 build's defines, so the device enables pipeline binaries
target_include_directories(headless_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(headless_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(headless_test PRIVATE amdnr_vk Vulkan::Vulkan)

add_executable(chain_test tests/chain_test.cpp)
# nrvk.hpp (upstream's test device) with the int4 build's defines, so the device enables pipeline binaries
target_include_directories(chain_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(chain_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(chain_test PRIVATE amdnr_vk Vulkan::Vulkan)

# size_test: which work extents answer most like native, and in what time (docs/GATES.md)
add_executable(size_test tests/size_test.cpp)
target_include_directories(size_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(size_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(size_test PRIVATE amdnr_vk Vulkan::Vulkan)
add_executable(level_test tests/level_test.cpp)
target_include_directories(level_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(level_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(level_test PRIVATE amdnr_vk Vulkan::Vulkan)

# hud_test: a stream of frames with HUD protection off or on (tests/hud_check.py makes them and judges)
add_executable(hud_test tests/hud_test.cpp)
target_include_directories(hud_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(hud_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(hud_test PRIVATE amdnr_vk Vulkan::Vulkan)
# look_test: pictures at several looks (amdnr_set_look), written out to be looked at
add_executable(look_test tests/look_test.cpp)
target_include_directories(look_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(look_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(look_test PRIVATE amdnr_vk Vulkan::Vulkan)

# shown_layer: a layer for below lsfg-vk that writes what is really presented (tests/shown_layer.cpp)
add_library(shown_layer MODULE tests/shown_layer.cpp)
target_include_directories(shown_layer PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include)

# guide_test: what the game's own depth and motion do for the picture, against a scene whose both are known
add_executable(guide_test tests/guide_test.cpp)
target_include_directories(guide_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(guide_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(guide_test PRIVATE amdnr_vk Vulkan::Vulkan Threads::Threads)
pkg_check_modules(ZSTD IMPORTED_TARGET libzstd)   # only for this test: the layer asks for it when a clip is made
if(ZSTD_FOUND)
  add_executable(clip_test tests/clip_test.cpp)
  target_include_directories(clip_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
  target_compile_options(clip_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
  target_link_libraries(clip_test PRIVATE amdnr_vk Vulkan::Vulkan PkgConfig::ZSTD)
endif()

add_executable(hdr_test tests/hdr_test.cpp)
target_include_directories(hdr_test PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(hdr_test PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_link_libraries(hdr_test PRIVATE amdnr_vk Vulkan::Vulkan)
enable_testing()
# What the limiter decides, against a game that exists only as numbers
add_executable(pacer_test tests/pacer_test.cpp)
target_link_libraries(pacer_test PRIVATE Threads::Threads)
add_test(NAME pacer COMMAND pacer_test)
# Which programs the layer runs in, and what a change leaves of a settings file
add_executable(profile_test tests/profile_test.cpp)
target_link_libraries(profile_test PRIVATE everlit_input)
add_test(NAME profile COMMAND profile_test)
# The pad: its reader against pads made with uinput, and the menu worked by one alone
add_executable(pads_test tests/pads_test.cpp)
target_link_libraries(pads_test PRIVATE everlit_input)
# default_cost: what the defaults cost, against tests/default_cost.txt (docs/GATES.md). 77: not on mains, not the performance profile, or the GPU is busy
add_executable(default_cost tests/default_cost.cpp)
target_include_directories(default_cost PRIVATE ${UPSTREAM}/toolchain/Vulkan-Headers/include ${UPSTREAM}/linux/src/core)
target_compile_options(default_cost PRIVATE ${NR_RDNA3_DEFINES} -DNR_INT4=1)
target_compile_definitions(default_cost PRIVATE DEFAULT_COST_FIGURES="${CMAKE_SOURCE_DIR}/tests/default_cost.txt")
target_link_libraries(default_cost PRIVATE amdnr_vk everlit_input Vulkan::Vulkan)
add_test(NAME default_cost COMMAND default_cost)
set_tests_properties(default_cost PROPERTIES SKIP_RETURN_CODE 77 RUN_SERIAL TRUE TIMEOUT 120)
add_test(NAME pad_reader COMMAND pads_test)
add_test(NAME pad_menu COMMAND bash ${CMAKE_SOURCE_DIR}/tests/pad.sh ${CMAKE_BINARY_DIR})
pkg_check_modules(XTEST IMPORTED_TARGET x11 xi xtst)
if(XTEST_FOUND)   # what goes to the open menu does not go to the game
  add_executable(grab_test tests/grab_test.cpp)
  target_link_libraries(grab_test PRIVATE PkgConfig::XTEST)
  add_test(NAME pad_and_keys_grab COMMAND bash ${CMAKE_SOURCE_DIR}/tests/grab.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pad_and_keys_grab PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL ON)
endif()
set_tests_properties(pad_reader pad_menu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 RUN_SERIAL ON)
add_test(NAME everywhere COMMAND bash ${CMAKE_SOURCE_DIR}/tests/everywhere.sh ${CMAKE_BINARY_DIR})
set_tests_properties(everywhere PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL ON)
if(Qt6_FOUND)   # the desktop app's window, clicked through without a screen
  add_executable(app_test tests/app_test.cpp src/core/extent.cpp)
  target_include_directories(app_test PRIVATE ${CORE} ${CMAKE_SOURCE_DIR}/include)
  target_link_libraries(app_test PRIVATE everlit_input nr_upstream_core_int4 Qt6::Widgets)
  target_compile_definitions(app_test PRIVATE GAMEFILE_DIR="${CMAKE_BINARY_DIR}/gamefile")
  add_test(NAME app COMMAND app_test)
  # the AppImage's first start, against an unpacked AppImage: run by tools/release/check.sh
  add_executable(setup_test EXCLUDE_FROM_ALL tests/setup_test.cpp src/core/extent.cpp)
  target_include_directories(setup_test PRIVATE ${CORE} ${CMAKE_SOURCE_DIR}/include)
  target_link_libraries(setup_test PRIVATE everlit_input nr_upstream_core_int4 Qt6::Widgets)
  set_tests_properties(app PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
endif()
# Auto HDR: its colours against the formula, then a window with it under the validation layer
add_executable(expand_test tests/expand_test.cpp ${EXPAND_SPV})
target_include_directories(expand_test PRIVATE ${GEN})
target_link_libraries(expand_test PRIVATE Vulkan::Vulkan)
add_test(NAME auto_hdr_colours COMMAND expand_test)
add_test(NAME auto_hdr COMMAND bash ${CMAKE_SOURCE_DIR}/tests/auto_hdr.sh ${CMAKE_BINARY_DIR})
add_test(NAME full_network COMMAND bash ${CMAKE_SOURCE_DIR}/tests/full.sh ${CMAKE_BINARY_DIR})
set_tests_properties(full_network PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL ON)
add_test(NAME calibrate COMMAND bash ${CMAKE_SOURCE_DIR}/tests/calibrate.sh ${CMAKE_BINARY_DIR})
set_tests_properties(auto_hdr calibrate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL ON)
# The file for a game's folder (src/gamefile), a Windows library: built only when asked for, by mingw-w64
option(EVERLIT_GAME_FILE "build the game data file, which stands in for a game's upscaler" OFF)
if(EVERLIT_GAME_FILE)
  find_program(MINGW x86_64-w64-mingw32-g++ REQUIRED)
  find_program(WINDRES x86_64-w64-mingw32-windres REQUIRED)
  set(GF ${CMAKE_BINARY_DIR}/gamefile)
  file(MAKE_DIRECTORY ${GF})
  set(PE -std=c++20 -O2 -static -s -D_WIN32_WINNT=0x0A00)
  add_custom_command(OUTPUT ${GF}/amd_fidelityfx.dll
    COMMAND ${MINGW} ${PE} -Wall -Wno-attributes -shared -I${UPSTREAM}/toolchain/Vulkan-Headers/include -o ${GF}/amd_fidelityfx.dll ${CMAKE_SOURCE_DIR}/src/gamefile/ffx.cpp -lversion
    DEPENDS src/gamefile/ffx.cpp src/gamefile/hand.hpp src/gamefile/share.h)
  add_custom_command(OUTPUT ${GF}/libxess.dll
    COMMAND ${MINGW} ${PE} -Wall -Wno-attributes -shared -I${UPSTREAM}/toolchain/Vulkan-Headers/include -o ${GF}/libxess.dll ${CMAKE_SOURCE_DIR}/src/gamefile/xess.cpp -lversion
    DEPENDS src/gamefile/xess.cpp src/gamefile/xess_names.inc src/gamefile/hand.hpp src/gamefile/share.h)
  add_custom_command(OUTPUT ${GF}/game.exe COMMAND ${MINGW} ${PE} -o ${GF}/game.exe ${CMAKE_SOURCE_DIR}/tests/gamefile/game.cpp -ld3d12 -ldxgi -ld3dcompiler -luser32 DEPENDS tests/gamefile/game.cpp)
  set(GF_FILES ${GF}/amd_fidelityfx.dll ${GF}/libxess.dll ${GF}/game.exe)
  foreach(v 2 9)
    add_custom_command(OUTPUT ${GF}/original${v}.dll
      COMMAND ${WINDRES} -DMAJOR=${v} ${CMAKE_SOURCE_DIR}/tests/gamefile/original.rc ${GF}/v${v}.o
      COMMAND ${MINGW} ${PE} -shared -o ${GF}/original${v}.dll ${CMAKE_SOURCE_DIR}/tests/gamefile/original.cpp ${GF}/v${v}.o -ld3d12 -ld3dcompiler
      DEPENDS tests/gamefile/original.cpp tests/gamefile/original.rc)
    add_custom_command(OUTPUT ${GF}/fsr${v}.dll   # with FSR's five functions only, as a game's file has them
      COMMAND ${MINGW} ${PE} -DFSR_ONLY -shared -o ${GF}/fsr${v}.dll ${CMAKE_SOURCE_DIR}/tests/gamefile/original.cpp ${GF}/v${v}.o -ld3d12 -ld3dcompiler
      DEPENDS tests/gamefile/original.cpp ${GF}/original${v}.dll)
    list(APPEND GF_FILES ${GF}/original${v}.dll ${GF}/fsr${v}.dll)
  endforeach()
  add_custom_target(gamefile ALL DEPENDS ${GF_FILES})
  add_test(NAME game_file COMMAND bash ${CMAKE_SOURCE_DIR}/tests/gamefile.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(game_file PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL ON)
endif()
add_executable(trust_test tests/trust_test.cpp)
add_test(NAME game_data_trust COMMAND trust_test)
if(ZSTD_FOUND)
  add_test(NAME game_data_clip COMMAND bash ${CMAKE_SOURCE_DIR}/tests/clip.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(game_data_clip PROPERTIES SKIP_RETURN_CODE 77)
endif()
add_test(NAME game_data COMMAND bash ${CMAKE_SOURCE_DIR}/tests/probe.sh ${CMAKE_BINARY_DIR})
set_tests_properties(game_data PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL ON)
set(AMDNR_ROOT $ENV{HOME}/.local/share/everlit/root CACHE PATH "shader tree from tools/assemble_root.sh")
set(AMDNR_TEST_PNG ${UPSTREAM}/docs/ngx-verification/310.9.16/renodx-style-stack/input/witcher3_1920x1080.png)
set(AMDNR_TEST_IN ${CMAKE_BINARY_DIR}/test_1920x1200.rgba8)
add_test(NAME prepare_input COMMAND python3 -c
  "from PIL import Image; import numpy as np; im=Image.open('${AMDNR_TEST_PNG}').convert('RGBA').crop((96,0,1824,1080)).resize((1920,1200),Image.BICUBIC); np.asarray(im).tofile('${AMDNR_TEST_IN}'); np.asarray(Image.open('${AMDNR_TEST_PNG}').convert('RGBA')).tofile('${CMAKE_BINARY_DIR}/test_1920x1080.rgba8')")
set_tests_properties(prepare_input PROPERTIES FIXTURES_SETUP input)
foreach(case "balanced;f16" "native;f16" "fast;srgb8" "high;bgra8" "faster;f16" "fastest;rgba8")
  list(GET case 0 preset)
  list(GET case 1 fmt)
  add_test(NAME headless_${preset}_${fmt} COMMAND headless_test ${AMDNR_TEST_IN} 1920 1200 --preset ${preset} --format ${fmt} --frames 3 --root ${AMDNR_ROOT})
  set_tests_properties(headless_${preset}_${fmt} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 600 RUN_SERIAL ON)
endforeach()
add_test(NAME golden_frame COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/golden_check.py ${CMAKE_BINARY_DIR} ${AMDNR_TEST_IN} 1920 1200 ${AMDNR_ROOT})
set_tests_properties(golden_frame PROPERTIES FIXTURES_REQUIRED input TIMEOUT 900 RUN_SERIAL ON)
foreach(size "1920;1200" "832;528")   # no broken values in the network's change, and next to none over 1.5
  list(GET size 0 w)
  list(GET size 1 h)
  add_test(NAME health_${w}x${h} COMMAND bash -c "python3 -c \"from PIL import Image; open('${CMAKE_BINARY_DIR}/health_${w}.rgba8', 'wb').write(Image.frombytes('RGBA', (1920, 1200), open('${AMDNR_TEST_IN}', 'rb').read()).resize((${w}, ${h}), Image.BOX).tobytes())\" && BENCH_HEALTH=1 $<TARGET_FILE:nr_bench> ${AMDNR_ROOT} ${CMAKE_BINARY_DIR}/health_${w}.rgba8 ${w} ${h} 1")
  set_tests_properties(health_${w}x${h} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 120 RUN_SERIAL ON)
endforeach()
foreach(case "pq;balanced" "pq;native" "pq2;balanced" "scrgb;balanced" "scrgb;native")
  list(GET case 0 space)
  list(GET case 1 preset)
  add_test(NAME hdr_${space}_${preset} COMMAND hdr_test ${AMDNR_TEST_IN} 1920 1200 --space ${space} --preset ${preset} --root ${AMDNR_ROOT})
  set_tests_properties(hdr_${space}_${preset} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 600 RUN_SERIAL ON)
endforeach()
foreach(kind rgba8 pq)   # a drawn HUD over a sliding picture: kept, and nothing else with it
  add_test(NAME hud_${kind} COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/hud_check.py ${CMAKE_BINARY_DIR} ${AMDNR_ROOT} 6 ${kind} ${CMAKE_BINARY_DIR}/test_1920x1080.rgba8 --gate)
  set_tests_properties(hud_${kind} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 600 RUN_SERIAL ON)
endforeach()
foreach(kind rgba8 pq)   # and by the game's own motion: at once
  add_test(NAME hud_motion_${kind} COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/hud_check.py ${CMAKE_BINARY_DIR} ${AMDNR_ROOT} 6 ${kind} ${CMAKE_BINARY_DIR}/test_1920x1080.rgba8\#zoom --motion --gate)
  set_tests_properties(hud_motion_${kind} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 600 RUN_SERIAL ON)
endforeach()
foreach(kind rgba8 pq scrgb)   # lettering and a menu, from the first frame on: kept, and a scene without them left alone
  add_test(NAME text_${kind} COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/text_check.py ${CMAKE_BINARY_DIR} ${AMDNR_ROOT} 6 ${kind} ${CMAKE_BINARY_DIR}/test_1920x1080.rgba8)
  set_tests_properties(text_${kind} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 120 RUN_SERIAL ON)
endforeach()
foreach(spread 2 3 4)   # a run over two, three and four frames: at rest, every setting changed in the middle of a run, and in HDR
  add_test(NAME spread_${spread} COMMAND chain_test ${AMDNR_TEST_IN} 1920 1200 --preset fast --format rgba8 --spread ${spread} --toggle 1 --frames 60 --root ${AMDNR_ROOT})
  add_test(NAME spread_hdr_${spread} COMMAND hdr_test ${AMDNR_TEST_IN} 1920 1200 --space pq --preset fast --steady 1 --spread ${spread} --foveated 1 --frames 12 --root ${AMDNR_ROOT})
  set_tests_properties(spread_${spread} spread_hdr_${spread} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 600 RUN_SERIAL ON)
endforeach()
foreach(case "steady_scene;2;--alike" "fast_third;3;--speed;3;--jitter" "fourth;4;--speed;1" "wrong_vectors;2;--speed;3;--wrong")   # the game's own depth and motion: better at edges, no worse anywhere, nothing without them
  list(POP_FRONT case name spread)
  add_test(NAME guide_${name} COMMAND guide_test --frames 24 --spread ${spread} ${case} --gate --root ${AMDNR_ROOT})
  set_tests_properties(guide_${name} PROPERTIES TIMEOUT 200 RUN_SERIAL ON)
endforeach()
set_tests_properties(guide_fourth PROPERTIES ENVIRONMENT EVERLIT_WORK_SIZE=832x528)   # its limits were set there; at 960x576 Edge guard alone is 1.3 % worse over all, not 0.8 (docs/GATES.md)
foreach(case "2;0" "2;1" "3;0" "3;1")   # more passes, every setting changed in the middle of a run, and in HDR
  list(GET case 0 passes)
  list(GET case 1 perf)
  add_test(NAME passes_${passes}_${perf} COMMAND chain_test ${AMDNR_TEST_IN} 1920 1200 --preset fast --two ${passes} --perf ${perf} --toggle 1 --frames 45 --root ${AMDNR_ROOT})
  add_test(NAME passes_hdr_${passes}_${perf} COMMAND hdr_test ${AMDNR_TEST_IN} 1920 1200 --space pq --passes ${passes} --perf ${perf} --steady 1 --spread 2 --foveated 1 --frames 12 --root ${AMDNR_ROOT})
  set_tests_properties(passes_${passes}_${perf} passes_hdr_${passes}_${perf} PROPERTIES FIXTURES_REQUIRED input TIMEOUT 600 RUN_SERIAL ON)
endforeach()
