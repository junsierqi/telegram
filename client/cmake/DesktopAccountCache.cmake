# Device-local authenticated cache routing; no Qt/platform code in client_core.
add_library(chat_desktop_account_storage STATIC
    app_desktop/accounts/account_cache.h
    app_desktop/accounts/account_cache.cpp
    app_desktop/accounts/account_registry.cpp
    app_desktop/desktop_local_passcode.cpp)
target_include_directories(chat_desktop_account_storage PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_account_storage PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_account_storage PUBLIC chat_client_storage Qt6::Core)
if(WIN32)
    target_link_libraries(chat_desktop_account_storage PRIVATE bcrypt crypt32 user32)
endif()
if(MSVC)
    target_compile_options(chat_desktop_account_storage PRIVATE /utf-8)
endif()
target_link_libraries(app_desktop PRIVATE chat_desktop_account_storage)

if(WIN32)
    add_executable(desktop_account_cache_test
        app_desktop/accounts/account_cache_test.cpp)
    target_link_libraries(desktop_account_cache_test PRIVATE
        chat_desktop_account_storage)
    target_compile_features(desktop_account_cache_test PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(desktop_account_cache_test PRIVATE /utf-8)
    endif()
endif()
