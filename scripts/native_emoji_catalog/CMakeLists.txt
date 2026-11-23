cmake_minimum_required(VERSION 3.25)
project(NativeEmojiCatalog LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(TDESKTOP_REFERENCE_ROOT "" CACHE PATH "Pinned, read-only Telegram source checkout")
if(NOT EXISTS "${TDESKTOP_REFERENCE_ROOT}/Telegram/codegen/codegen/emoji/data.cpp")
    message(FATAL_ERROR "Set TDESKTOP_REFERENCE_ROOT to the populated pinned checkout")
endif()
find_package(Qt6 REQUIRED COMPONENTS Core)
set(codegen "${TDESKTOP_REFERENCE_ROOT}/Telegram/codegen")
add_executable(native_emoji_catalog export.cpp
    "${codegen}/codegen/emoji/data.cpp"
    "${codegen}/codegen/emoji/data_read.cpp"
    "${codegen}/codegen/emoji/data_old.cpp"
    "${codegen}/codegen/common/logging.cpp")
target_include_directories(native_emoji_catalog PRIVATE
    "${codegen}" "${TDESKTOP_REFERENCE_ROOT}/Telegram/lib_base")
target_precompile_headers(native_emoji_catalog PRIVATE <algorithm>)
target_link_libraries(native_emoji_catalog PRIVATE Qt6::Core)
