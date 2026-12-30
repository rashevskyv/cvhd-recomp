# cvhd - ReXGlue Recompiled Project
#
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(cvhd LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The SDK's byte-swap helpers use SSSE3 / SSE4.1 intrinsics (stuntdouble does the same).
if(NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    add_compile_options(-mssse3 -msse4.1)
endif()

if(NINTENDO_SWITCH)
    # Handed to the SDK (switch/sdk-edits.py): the Horizon replacements for its POSIX sources.
    set(CVHD_SWITCH_HOST "${CMAKE_CURRENT_SOURCE_DIR}/switch/host")
    set(REXGLUE_SWITCH_INCLUDE_DIR "${CVHD_SWITCH_HOST}/include")
    set(REXGLUE_SWITCH_CORE_SOURCES
        ${CVHD_SWITCH_HOST}/memory_nx.cpp
        ${CVHD_SWITCH_HOST}/mapped_memory_nx.cpp
        ${CVHD_SWITCH_HOST}/fiber_nx.cpp
        ${CVHD_SWITCH_HOST}/exception_handler_nx.cpp
        ${CVHD_SWITCH_HOST}/seh_nx.cpp)
    set(REXGLUE_SWITCH_UI_SOURCES
        ${CVHD_SWITCH_HOST}/ui/window_nx.cpp
        ${CVHD_SWITCH_HOST}/ui/windowed_app_context_nx.cpp)
    set(REXGLUE_SWITCH_MAIN_SOURCE ${CVHD_SWITCH_HOST}/ui/windowed_app_main_nx.cpp)
    set(REXGLUE_SWITCH_INPUT_SOURCES ${CVHD_SWITCH_HOST}/input/nx_input_driver.cpp)
    # newlib hides POSIX declarations (fileno, fdopen, tm_gmtoff) under strict -std=c++23.
    add_compile_definitions(_GNU_SOURCE)
    # Horizon has no time zones (newlib has no tm_gmtoff): spdlog logs in UTC.
    add_compile_definitions(SPDLOG_NO_TZ_OFFSET)
    # vulkan.hpp has no dlopen for this platform; the driver is linked statically.
    add_compile_definitions(VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL=0)
    # newlib/libnx gaps, in every translation unit.
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-include>"
                        "$<$<COMPILE_LANGUAGE:C,CXX>:${REXGLUE_SWITCH_INCLUDE_DIR}/switch_compat.h>")
    include_directories(${REXGLUE_SWITCH_INCLUDE_DIR})
    # For the guest code (tools/nx_fast_codegen.py): guest memory is read at every width, so no strict aliasing with
    # plain loads; GCC 16.1's early register allocator broke NEON vperm lookups at -O3 in the TMNT port.
    # No -ffp-contract=off (TMNT has it): the codegen writes vmaddfp as mul + add, and only GCC's contraction fuses it.
    add_compile_options(-fno-strict-aliasing -mearly-ra=none)
    option(CVHD_KEEP_VOLATILE "Guest loads stay volatile (rex/nx_guest_mem.h), to compare" OFF)
    if(CVHD_KEEP_VOLATILE)
        add_compile_definitions(CVHD_KEEP_VOLATILE)
    endif()
    # devkitPro's rule overrides make Release "-g -O2": the recompiled guest code (the whole CPU budget of
    # the game) gets -O3 like the SDK (which sets it itself). sa2-nx/usf4-nx ship -O3 for the guest code too.
    foreach(lang C CXX)
        string(REPLACE "-O2" "-O3" CMAKE_${lang}_FLAGS_RELEASE "${CMAKE_${lang}_FLAGS_RELEASE}")
    endforeach()
    # generated/rexglue.cmake (rewritten by every codegen run) runs the rexglue CLI as a build step:
    # the cross build takes the host-built one.
    set(REXGLUE_HOST_CLI "${REXSDK_DIR}/out/linux-amd64/Release/rexglue" CACHE FILEPATH "Host rexglue CLI")
    add_executable(rex::rexglue IMPORTED GLOBAL)
    set_target_properties(rex::rexglue PROPERTIES IMPORTED_LOCATION "${REXGLUE_HOST_CLI}")
endif()

if(ANDROID)
    # Android arm64 (android/build.sh; the SDK side is patches/sdk-edits-android.py). bionic has no
    # ucontext: the Switch port's fiber is plain AArch64 and is used as it is.
    set(REXGLUE_ANDROID_CORE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/switch/host/fiber_nx.cpp")
    # As on the Switch: the CLI is the host-built one (the codegen itself runs in the Linux build).
    set(REXGLUE_HOST_CLI "${REXSDK_DIR}/out/linux-amd64/Release/rexglue" CACHE FILEPATH "Host rexglue CLI")
    add_executable(rex::rexglue IMPORTED GLOBAL)
    set_target_properties(rex::rexglue PROPERTIES IMPORTED_LOCATION "${REXGLUE_HOST_CLI}")
endif()

# GPU backends from this tree, compiled into the SDK's GPU plugin (switch/sdk-edits.py adds the hook):
# the trace backend (--gpu_backend=trace: the command processor runs, every draw's state is logged,
# nothing is drawn) on every platform; the deko3d renderer on the Switch (docs/native-renderer-plan.md).
# -DCVHD_DK_GL_HOST=ON: the deko3d backend over the OpenGL stand-in on Linux (docs/LINUX-TEST-HOST.md). Off by default:
# PC builds use the SDK's Vulkan renderer, and the stand-in is not kept in step with the Switch backend (0.291: link errors).
option(CVHD_DK_GL_HOST "Linux: the deko3d backend over OpenGL (test host)" OFF)
set(REXGPU_XENOS_EXTRA_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/trace_backend.cpp")
if(NINTENDO_SWITCH AND NOT NINTENDO_SWITCH2)  # Switch 2: no deko3d, the SDK's Vulkan renderer
    list(APPEND REXGPU_XENOS_EXTRA_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/deko3d_backend.cpp")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CVHD_DK_GL_HOST)
    # The same backend over an OpenGL stand-in for libdeko3d (headless EGL, Mesa): a Linux test host
    # for the backend logic. Needs EGL/egl.h (apt: libegl-dev libgl-dev); off when it is missing.
    find_path(CVHD_EGL_INCLUDE EGL/egl.h)
    if(CVHD_EGL_INCLUDE)
        list(APPEND REXGPU_XENOS_EXTRA_SOURCES
             "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/deko3d_backend.cpp"
             "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/dk_gl/dk_gl_shim.cpp")
        # The backend includes switch/host/include/rex/*.h by relative path: that folder also holds the Switch shims
        # (endian.h, dlfcn.h, sys/) that would hide the system headers of every other file.
    endif()
endif()

# The character DLLs (manifest [[modules]]) are shared libraries loaded with dlopen, or on the Switch (no
# dlopen) static libraries linked into the executable: switch/sdk-edits.py "Guest DLL modules".
# CVHD_STATIC_MODULES=ON tests the static path on Linux. Android takes the static path too: one libmain.so instead
# of 116 libraries, and the memcpy/memset hooks of src/guest_hooks.cpp reach the modules.
option(CVHD_STATIC_MODULES "Link the character DLL modules into the executable (always on the Switch and Android)" OFF)
if(NINTENDO_SWITCH OR ANDROID OR CVHD_STATIC_MODULES)
    set(REXGLUE_STATIC_MODULES ON)
    # tools/module_keep_symbols.py reads the hook file: a module is joined again when the hooks change.
    set(REXGLUE_MODULE_KEEP_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/guest_hooks.cpp")
endif()

# DLC code modules: their function-table slots (generated/rex_dll_tables.h) follow the generated code.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/generated/dlc")
    execute_process(COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/dlc_modules.py" tables
        "${CMAKE_CURRENT_SOURCE_DIR}/generated" RESULT_VARIABLE _cvhd_dlc_tables_rc)
    if(NOT _cvhd_dlc_tables_rc EQUAL 0)
        message(FATAL_ERROR "tools/dlc_modules.py tables failed")
    endif()
endif()
include(generated/rexglue.cmake)

# Sources
set(CVHD_SOURCES
    src/main.cpp
    src/guest_hooks.cpp
    src/package_installer.cpp
)

if(WIN32)
    add_executable(cvhd WIN32 ${CVHD_SOURCES})
elseif(ANDROID)
    # libmain.so, loaded by SDL's activity (android/java).
    add_library(cvhd SHARED ${CVHD_SOURCES} android/touch_input_driver.cpp android/second_screen.cpp)
    set_target_properties(cvhd PROPERTIES OUTPUT_NAME main)
    # Calls between the recompiled functions stay inside the library: no PLT stub per call.
    target_link_options(cvhd PRIVATE -Wl,-Bsymbolic-functions)
else()
    add_executable(cvhd ${CVHD_SOURCES})
endif()

rexglue_setup_target(cvhd GPU_PLUGINS xenos)
# CVHD_PGO=gen | use (switch/build.sh), the recompiled game code only: gen counts every branch and the exit writes
# sdmc:/switch/cvhd/gcda/*.gcda (userAppExit); use lays the code out by those counts. Build both in one folder:
# a .gcda is named after its object's full path. A gen build is for measuring, never for a release.
set(CVHD_PGO "" CACHE STRING "Profile-guided optimisation of the game code: gen, use or nothing")
set(CVHD_PGO_DIR "" CACHE PATH "CVHD_PGO=use: the folder with the .gcda files")
if(CVHD_PGO STREQUAL "gen")
    target_compile_options(cvhd_recomp PRIVATE -fprofile-generate=sdmc:/switch/cvhd/gcda -fno-profile-values -fprofile-update=single)
    target_link_options(cvhd PRIVATE -fprofile-generate -Wl,-u,__gcov_dump)
elseif(CVHD_PGO STREQUAL "use")
    target_compile_options(cvhd_recomp PRIVATE -fprofile-use=${CVHD_PGO_DIR} -fprofile-correction -fprofile-partial-training -fno-profile-values -Wno-missing-profile)
endif()
if(REXGLUE_STATIC_MODULES)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/module_registry.cpp" APPEND PROPERTY
                 COMPILE_DEFINITIONS REX_STATIC_MODULES=1)
    target_sources(cvhd PRIVATE ${REXGLUE_STATIC_MODULE_OBJECTS})
endif()
# Census of the game's Direct3D entry points (docs/native-renderer-plan.md M1): counting wrappers
# for every recompiled function in the D3D range, generated by tools/census_gen.py. Linux only.
option(CVHD_CENSUS "Count calls of the recompiled functions in the Direct3D range" OFF)
if(CVHD_CENSUS)
    target_sources(cvhd PRIVATE src/census/census_generated.cpp)
endif()

# The SDK's UI headers include imgui.h (headers only: ImGui is compiled into rexruntime).
if(REXSDK_DIR)
    target_include_directories(cvhd PRIVATE "${REXSDK_DIR}/thirdparty/imgui")
endif()

# --- Nintendo Switch (devkitA64 + libnx + mesa-switch NVK), see CLAUDE.md step 4 ---------------
if(NINTENDO_SWITCH)
    set(NVK_SDK "" CACHE PATH "mesa-switch NVK install (lib/libvulkan.a)")
    set(CVHD_SWITCH_HOST "${CMAKE_CURRENT_SOURCE_DIR}/switch/host")
    target_sources(cvhd PRIVATE
        ${CVHD_SWITCH_HOST}/switch_nx.cpp
        ${CVHD_SWITCH_HOST}/nx_trace.cpp
        ${CVHD_SWITCH_HOST}/nx_menu.cpp
        ${CVHD_SWITCH_HOST}/nx_glyphs.cpp
        ${CVHD_SWITCH_HOST}/frame_recorder.cpp
        ${CVHD_SWITCH_HOST}/membench_nx.cpp
        ${CVHD_SWITCH_HOST}/switch_compat.c
    )
    set(CVHD_VERSION "0.0.unknown" CACHE STRING "NACP display version, from git (switch/build.sh)")
    # cvhd_version.h is written by switch/build.sh into the build dir on every build.
    target_include_directories(cvhd PRIVATE ${CVHD_SWITCH_HOST}/include ${CMAKE_BINARY_DIR} "$ENV{DEVKITPRO}/portlibs/switch/include")  # lz4.h (frame_recorder.cpp)
    target_link_options(cvhd PRIVATE
        -Wl,--wrap=__syscall_thread_create
        -Wl,--wrap=rmutexLock
        -Wl,--wrap=rmutexTryLock
        -Wl,--wrap=rmutexUnlock
        -Wl,-u,vk_icdGetInstanceProcAddr
    )
    # zstd, expat and zlib from devkitPro portlibs (the SDK links them on Linux through the system).
    # deko3d (libnx's native GPU API) for the deko3d backend (src/gpu/deko3d_backend.cpp).
    if(NINTENDO_SWITCH2)
        # Switch 2 (switch2/build.sh): the Switch layer with __SWITCH2__ set, OunceVK, and an exit that ends every thread.
        target_sources(cvhd PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/switch2/host/nx2_exit.cpp")
        target_link_options(cvhd PRIVATE
            -Wl,--wrap=exit
            -Wl,--wrap=abort
            -Wl,--wrap=__syscall_thread_exit
            -Wl,--wrap=__syscall_cond_signal
            -Wl,--wrap=__syscall_cond_wait
            -Wl,--wrap=__syscall_cond_wait_recursive
        )
        target_link_libraries(cvhd PRIVATE vulkan lz4 zstd expat z nx m stdc++)
    else()
        target_link_libraries(cvhd PRIVATE "${NVK_SDK}/lib/libvulkan.a" deko3d lz4 zstd expat z nx m stdc++)
    endif()
    # nx_create_nro takes no NAME/AUTHOR/VERSION (it silently made a default NACP: "cvhd",
    # "Unspecified Author", 1.0.0 until 0.55): the NACP is generated here and handed to it.
    nx_generate_nacp(cvhd.nacp NAME "Castlevania HD" AUTHOR "cvhd-recomp" VERSION "${CVHD_VERSION}")
    nx_create_nro(cvhd NACP cvhd.nacp)
endif()
