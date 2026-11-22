cmake_minimum_required(VERSION 3.24)
project(native_typing_reference LANGUAGES CXX)
find_package(Qt6 REQUIRED COMPONENTS Core Gui)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(NOT REFERENCE_ROOT OR NOT LIB_UI_ROOT)
    message(FATAL_ERROR "REFERENCE_ROOT and LIB_UI_ROOT must name the pinned source worktrees")
endif()
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../validate_desktop_native_typing.py"
    --reference-root "${REFERENCE_ROOT}" --lib-ui-root "${LIB_UI_ROOT}"
    --prepare-dir "${CMAKE_CURRENT_BINARY_DIR}/reference"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(native_typing_reference export.cpp)
target_include_directories(native_typing_reference PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/reference")
target_link_libraries(native_typing_reference PRIVATE Qt6::Core Qt6::Gui)
target_compile_features(native_typing_reference PRIVATE cxx_std_20)
