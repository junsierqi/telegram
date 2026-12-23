# Native-host dependency setup for the shared Qt image renderer. Device Rust
# targets, SDK/linker setup and device acceptance belong to the mobile phase.
# Keep the existing cross-built mobile app independent until it consumes this API.
if(CMAKE_CROSSCOMPILING)
    return()
endif()

find_program(CLIENT_RUSTC_EXECUTABLE NAMES rustc
    HINTS "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin" REQUIRED)
get_filename_component(_tlottie_source "${CMAKE_CURRENT_LIST_DIR}/../../third_party/tlottie" ABSOLUTE)
set(_tlottie_output_dir "${CMAKE_CURRENT_BINARY_DIR}/animation-engine/$<CONFIG>")
set(_tlottie_output "${_tlottie_output_dir}/${CMAKE_STATIC_LIBRARY_PREFIX}tlottie${CMAKE_STATIC_LIBRARY_SUFFIX}")
file(GLOB_RECURSE _tlottie_rust_sources CONFIGURE_DEPENDS "${_tlottie_source}/src/*.rs")

# The pinned upstream std/cpu/c-api configuration has no mandatory crate
# dependencies or build script. Invoke rustc directly: no registry/network,
# upstream source/FFI/panic behavior unchanged, and no Wallet dependencies.
add_custom_command(OUTPUT "${_tlottie_output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_tlottie_output_dir}"
    COMMAND "${CLIENT_RUSTC_EXECUTABLE}" --crate-name tlottie --crate-type staticlib
        --edition=2021 --cfg "feature=\"std\"" --cfg "feature=\"cpu\"" --cfg "feature=\"c-api\""
        -C opt-level=3 -C lto=fat -C codegen-units=1
        "${_tlottie_source}/src/lib.rs" -o "${_tlottie_output}"
    DEPENDS ${_tlottie_rust_sources} "${_tlottie_source}/UPSTREAM.json"
    COMMENT "Building pinned shared CPU animation engine"
    VERBATIM)
add_custom_target(client_animation_engine_build DEPENDS "${_tlottie_output}")
add_library(client_animation_engine STATIC IMPORTED GLOBAL)
foreach(_config IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    if(_config STREQUAL "DEBUG")
        set(_directory Debug)
    elseif(_config STREQUAL "RELEASE")
        set(_directory Release)
    elseif(_config STREQUAL "RELWITHDEBINFO")
        set(_directory RelWithDebInfo)
    else()
        set(_directory MinSizeRel)
    endif()
    set_property(TARGET client_animation_engine PROPERTY IMPORTED_LOCATION_${_config}
        "${CMAKE_CURRENT_BINARY_DIR}/animation-engine/${_directory}/${CMAKE_STATIC_LIBRARY_PREFIX}tlottie${CMAKE_STATIC_LIBRARY_SUFFIX}")
endforeach()
set_property(TARGET client_animation_engine PROPERTY IMPORTED_LOCATION
    "${CMAKE_CURRENT_BINARY_DIR}/animation-engine/${CMAKE_BUILD_TYPE}/${CMAKE_STATIC_LIBRARY_PREFIX}tlottie${CMAKE_STATIC_LIBRARY_SUFFIX}")
set_property(TARGET client_animation_engine PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${_tlottie_source}/include")
add_dependencies(client_animation_engine client_animation_engine_build)
if(WIN32)
    # Native-static-libs reported by the pinned source Windows prototype.
    target_link_libraries(client_animation_engine INTERFACE kernel32 ntdll userenv ws2_32 dbghelp)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(client_animation_engine INTERFACE Threads::Threads ${CMAKE_DL_LIBS} m)
    if(APPLE)
        target_link_libraries(client_animation_engine INTERFACE "-framework Security" "-framework CoreFoundation" iconv resolv)
    endif()
endif()

# Qt SDKs built with system zlib do not export the bundled private package.
# Keep renderer and archive callers on the same available dependency.
if(NOT TARGET Qt6::ZlibPrivate)
    find_package(Qt6ZlibPrivate QUIET)
endif()
add_library(chat_client_zlib INTERFACE)
if(TARGET Qt6::ZlibPrivate)
    target_link_libraries(chat_client_zlib INTERFACE Qt6::ZlibPrivate)
else()
    find_package(ZLIB REQUIRED)
    target_link_libraries(chat_client_zlib INTERFACE ZLIB::ZLIB)
endif()
get_filename_component(_ffmpeg_headers "${CMAKE_CURRENT_LIST_DIR}/../../third_party/ffmpeg" ABSOLUTE)
set(_ffmpeg_config "${CMAKE_CURRENT_BINARY_DIR}/animation-engine/include")
include(TestBigEndian)
test_big_endian(_animation_big_endian)
if(_animation_big_endian)
    set(_animation_endian 1)
else()
    set(_animation_endian 0)
endif()
set(_animation_unaligned 0)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|i.86|aarch64|arm64|ARM64)$")
    set(_animation_unaligned 1)
endif()
file(MAKE_DIRECTORY "${_ffmpeg_config}/libavutil")
file(WRITE "${_ffmpeg_config}/libavutil/avconfig.h"
    "#pragma once\n#define AV_HAVE_BIGENDIAN ${_animation_endian}\n#define AV_HAVE_FAST_UNALIGNED ${_animation_unaligned}\n")
add_library(chat_client_animation STATIC
    animation/lottie_animation.h animation/lottie_animation.cpp
    animation/frame_geometry.h media/sticker_limits.h
    animation/sticker_animation.h animation/sticker_animation.cpp
    animation/webm_animation.h animation/webm_animation.cpp)
target_include_directories(chat_client_animation PRIVATE "${_ffmpeg_config}" "${_ffmpeg_headers}")
target_include_directories(chat_client_animation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_client_animation PUBLIC cxx_std_20)
target_link_libraries(chat_client_animation PUBLIC Qt6::Gui PRIVATE chat_client_zlib client_animation_engine)
add_executable(lottie_animation_test animation/lottie_animation_test.cpp)
target_link_libraries(lottie_animation_test PRIVATE chat_client_animation chat_client_zlib)
target_compile_definitions(lottie_animation_test PRIVATE
    ANIMATION_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/animation/tests/fixtures")
add_executable(webm_animation_test animation/webm_animation_test.cpp)
target_link_libraries(webm_animation_test PRIVATE chat_client_animation)
target_compile_definitions(webm_animation_test PRIVATE
    ANIMATION_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/animation/tests/fixtures")
add_executable(sticker_animation_test animation/sticker_animation_test.cpp)
target_link_libraries(sticker_animation_test PRIVATE chat_client_animation)
target_compile_definitions(sticker_animation_test PRIVATE
    ANIMATION_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/animation/tests/fixtures")
