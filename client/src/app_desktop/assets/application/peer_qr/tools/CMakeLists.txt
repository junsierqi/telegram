cmake_minimum_required(VERSION 3.20)
project(native_peer_qr_dog_frames LANGUAGES CXX)
find_package(Qt6 REQUIRED COMPONENTS Core Gui)
# RLOTTIE_ROOT contains the verified pinned source and its Release build.
add_library(pinned_rlottie SHARED IMPORTED)
set_target_properties(pinned_rlottie PROPERTIES
 IMPORTED_IMPLIB "${RLOTTIE_ROOT}/build/rlottie-build/Release/rlottie.lib"
 IMPORTED_LOCATION "${RLOTTIE_ROOT}/build/out/Release/rlottie.dll"
 INTERFACE_INCLUDE_DIRECTORIES "${RLOTTIE_ROOT}/source/inc")
add_executable(native_peer_qr_dog_frames export.cpp)
target_link_libraries(native_peer_qr_dog_frames PRIVATE pinned_rlottie Qt6::Core Qt6::Gui)
set_property(TARGET native_peer_qr_dog_frames PROPERTY CXX_STANDARD 17)
