# Device connection policy stays in the desktop adapter, outside portable Core.
find_package(Qt6 REQUIRED COMPONENTS Network)
add_library(chat_desktop_proxy_connections STATIC
    app_desktop/proxy/connection_policy.h
    app_desktop/proxy/connection_policy.cpp
    app_desktop/proxy/device_proxy_credentials.h
    app_desktop/proxy/device_proxy_credentials.cpp)
target_include_directories(chat_desktop_proxy_connections PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_proxy_connections PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_proxy_connections
    PUBLIC client_core Qt6::Core Qt6::Network
    PRIVATE chat_desktop_account_storage)
if(MSVC)
    target_compile_options(chat_desktop_proxy_connections PRIVATE /utf-8)
endif()
add_executable(desktop_proxy_connections_test app_desktop/proxy/desktop_proxy_connections_test.cpp)
target_link_libraries(desktop_proxy_connections_test PRIVATE chat_desktop_proxy_connections)
if(MSVC)
    target_compile_options(desktop_proxy_connections_test PRIVATE /utf-8)
endif()
target_link_libraries(app_desktop PRIVATE chat_desktop_proxy_connections)
target_link_libraries(chat_desktop_intro_language PRIVATE chat_desktop_proxy_connections)

target_sources(app_desktop PRIVATE
    app_desktop/tests/proxy_runtime_smoke.h
    app_desktop/tests/proxy_runtime_smoke.cpp)
