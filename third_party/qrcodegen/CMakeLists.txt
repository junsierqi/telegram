# Project Nayuki QR Code generator v1.8.0; exact source/license hashes are in
# provenance.json. Keep this encoder independent of any frontend framework.
add_library(client_qrcode STATIC qrcodegen.cpp qrcodegen.hpp)
target_include_directories(client_qrcode PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(client_qrcode PUBLIC cxx_std_11)
