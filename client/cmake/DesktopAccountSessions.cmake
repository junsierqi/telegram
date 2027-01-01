# Desktop Qt event/activation adapter; portable account state stays in client_core.
add_library(chat_desktop_account_sessions STATIC
    app_desktop/accounts/account_runtime.h
    app_desktop/accounts/account_runtime.cpp
    app_desktop/accounts/account_window_registry.h
    app_desktop/accounts/account_window_registry.cpp
    app_desktop/accounts/saved_account_recovery.h
    app_desktop/accounts/saved_account_recovery.cpp
    app_desktop/accounts/authentication_controller.h
    app_desktop/accounts/authentication_controller.cpp
    app_desktop/accounts/phone_sign_in_controller.h
    app_desktop/accounts/phone_sign_in_controller.cpp)
target_include_directories(chat_desktop_account_sessions PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_account_sessions PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_account_sessions PUBLIC client_core chat_desktop_account_storage Qt6::Core)
target_link_libraries(chat_desktop_account_sessions PRIVATE chat_desktop_mentions chat_desktop_proxy_connections)

add_executable(account_runtime_test app_desktop/tests/account_runtime_test.cpp)
target_link_libraries(account_runtime_test PRIVATE chat_desktop_account_sessions)
add_executable(account_window_registry_test app_desktop/tests/account_window_registry_test.cpp)
target_link_libraries(account_window_registry_test PRIVATE chat_desktop_account_sessions)
if(MSVC)
    target_compile_options(chat_desktop_account_sessions PRIVATE /utf-8)
    target_compile_options(account_runtime_test PRIVATE /utf-8)
    target_compile_options(account_window_registry_test PRIVATE /utf-8)
endif()
target_link_libraries(app_desktop PRIVATE chat_desktop_account_sessions)
